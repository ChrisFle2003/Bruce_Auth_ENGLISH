#include "bruce/auth/auth.hpp"
#include <sodium.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
using namespace bruce::auth;
namespace {
std::atomic<bool> block_next=false,waiting=false,released=false;
int notify_fd=-1;
void check(bool value,const char* why){if(!value)throw Error(why);}
void wait_for_block(){
  auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
  while(!waiting.load()&&std::chrono::steady_clock::now()<until)std::this_thread::yield();
  check(waiting.load(),"Argon2id call was not reached");
}
}
extern "C" int __real_crypto_pwhash(unsigned char*,unsigned long long,const char*,unsigned long long,const unsigned char*,unsigned long long,size_t,int);
extern "C" int __wrap_crypto_pwhash(unsigned char* out,unsigned long long outlen,const char* pass,unsigned long long passlen,const unsigned char* salt,unsigned long long ops,size_t mem,int alg){
  if(block_next.exchange(false)){
    waiting.store(true);
    if(notify_fd>=0){char signal='x';(void)write(notify_fd,&signal,1);while(true)pause();}
    while(!released.load())std::this_thread::yield();
  }
  return __real_crypto_pwhash(out,outlen,pass,passlen,salt,ops,mem,alg);
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-kdf-lock-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    block_next.store(true);waiting.store(false);released.store(false);
    auto first=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    wait_for_block();
    auto concurrent_start=std::chrono::steady_clock::now();
    auto status=std::async(std::launch::async,[&]{return auth.status("Artificial").version;});
    auto backup=std::async(std::launch::async,[&]{auth.backup(base/"backup",base/"key");});
    auto status_ready=status.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    auto backup_ready=backup.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    const auto concurrent_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-concurrent_start).count();
    released.store(true);
    check(status_ready&&backup_ready,"Argon2id held the global lock against status or backup");
    check(status.get()==1,"status saw an uncommitted version");backup.get();
    check(first.get()==LoginResult::advanced,"first valid login failed");
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService restored_auth(recovered);
    check(restored_auth.status("Artificial").version==1,"backup included an uncommitted login");
    check(auth.status("Artificial").version==2,"first login advanced incorrectly");

    block_next.store(true);waiting.store(false);released.store(false);
    auto delayed=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    wait_for_block();
    auto winner=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    auto winner_ready=winner.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    released.store(true);
    check(winner_ready,"second login could not advance during first KDF");
    check(winner.get()==LoginResult::advanced&&delayed.get()==LoginResult::advanced,"competing valid login failed");
    check(auth.status("Artificial").version==4,"valid logins did not each advance exactly once");

    block_next.store(true);waiting.store(false);released.store(false);
    auto wrong=bytes("WRONG-ARTIFICIAL-PASSWORD");
    auto rejected=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",wrong,factor);});
    wait_for_block();
    auto valid=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    auto valid_ready=valid.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    released.store(true);
    check(valid_ready,"valid login waited for invalid KDF");
    check(valid.get()==LoginResult::advanced&&rejected.get()==LoginResult::rejected,"valid/invalid race was mishandled");
    check(auth.status("Artificial").version==5,"invalid login changed the version");

    block_next.store(true);waiting.store(false);released.store(false);
    auto retried=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    wait_for_block();
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"first competing change failed");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"second competing change failed");
    released.store(true);
    check(retried.get()==LoginResult::advanced&&auth.status("Artificial").version==8,
          "repeated changes lost a login advancement");

    int pipefd[2];check(pipe(pipefd)==0,"pipe failed");
    auto child=fork();check(child>=0,"fork failed");
    if(child==0){
      close(pipefd[0]);notify_fd=pipefd[1];block_next.store(true);waiting.store(false);released.store(false);
      try{(void)auth.authenticate_and_advance("Artificial",password,factor);}catch(...){}
      _exit(90);
    }
    close(pipefd[1]);pollfd event{pipefd[0],POLLIN,0};
    auto polled=poll(&event,1,5000);char signal=0;
    auto n=polled==1?read(pipefd[0],&signal,1):-1;close(pipefd[0]);
    if(n!=1||signal!='x'){kill(child,SIGKILL);waitpid(child,nullptr,0);throw Error("child did not enter Argon2id");}
    kill(child,SIGKILL);check(waitpid(child,nullptr,0)==child,"child wait failed");
    check(auth.status("Artificial").version==8,"aborted login changed the version");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,
          "aborted login stranded a computation slot");
    check(auth.status("Artificial").version==9,"post-abort login advanced incorrectly");

    block_next.store(true);waiting.store(false);released.store(false);
    auto tampered=std::async(std::launch::async,[&]{
      try{(void)auth.authenticate_and_advance("Artificial",password,factor);return false;}
      catch(const Error&){return true;}
    });
    wait_for_block();
    for(const auto& entry:std::filesystem::directory_iterator(paths.secrets)){
      if(!entry.path().filename().string().starts_with("u-"))continue;
      std::fstream file(entry.path(),std::ios::in|std::ios::out|std::ios::binary);
      check(file.good(),"cannot open synthetic active record");
      file.seekg(-1,std::ios::end);char tail=0;file.get(tail);
      file.seekp(-1,std::ios::end);file.put(static_cast<char>(tail^1));
      check(file.good(),"cannot alter synthetic active record");
    }
    released.store(true);
    check(tampered.get(),"tampered active record was accepted after KDF");
    std::cout<<"kdf lock: status_and_backup_ms="<<concurrent_ms<<"; races, retries, abort and tamper passed\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception& e){
    released.store(true);
    std::cerr<<"kdf lock: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);return 1;
  }
}
