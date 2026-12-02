#include "bruce/auth/auth.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <filesystem>
#include <future>
#include <iostream>
#include <string_view>
#include <thread>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
using namespace bruce::auth;
namespace {
std::atomic<bool> armed=false,waiting=false,released=false;
std::atomic<int> scan_hits=0;
std::atomic<bool> flood=false;
int notify_fd=-1;
void check(bool v,const char* message){if(!v)throw Error(message);}
}
extern "C" dirent* __real_readdir(DIR*);
extern "C" dirent* __wrap_readdir(DIR* dir){
  if(flood.load(std::memory_order_relaxed)){
    static thread_local int injected=0;
    static thread_local dirent synthetic{};
    if(injected++<1000001){
      std::snprintf(synthetic.d_name,sizeof(synthetic.d_name),".tmp-artificial-injected");
      return &synthetic;
    }
  }
  auto* entry=__real_readdir(dir);
  if(entry&&armed.load(std::memory_order_acquire)&&
     std::string_view(entry->d_name)==".tmp-artificial-control"){
    scan_hits.fetch_add(1,std::memory_order_relaxed);
    waiting.store(true,std::memory_order_release);
    if(notify_fd>=0){char signal='x';(void)write(notify_fd,&signal,1);while(true)pause();}
    while(!released.load(std::memory_order_acquire))std::this_thread::yield();
  }
  return entry;
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-temp-scan-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    auto tmp=paths.secrets/".tmp-artificial-control";
    int fd=open(tmp.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    check(fd>=0,"cannot create synthetic temp file");close(fd);
    std::exception_ptr backup_error;
    armed.store(true,std::memory_order_release);
    std::thread backup([&]{try{auth.backup(base/"backup",base/"key");}catch(...){backup_error=std::current_exception();}});
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!waiting.load(std::memory_order_acquire)&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
    if(!waiting.load(std::memory_order_acquire)){released.store(true);backup.join();throw Error("temp scan was not reached");}
    auto login_start=std::chrono::steady_clock::now();
    auto login=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    const bool independent=login.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    const auto login_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-login_start).count();
    if(!independent){released.store(true);backup.join();throw Error("temp scan blocked a valid login");}
    check(login.get()==LoginResult::advanced,"concurrent login rejected");
    auto registration=std::async(std::launch::async,[&]{return auth.register_user("NewArtificial",password,factor).version;});
    const bool registration_waited=registration.wait_for(std::chrono::milliseconds(100))==std::future_status::timeout;
    released.store(true,std::memory_order_release);backup.join();armed.store(false);
    check(registration_waited,"registration changed membership during the scan");
    if(backup_error)std::rethrow_exception(backup_error);
    check(scan_hits.load(std::memory_order_relaxed)>=2,"concurrent directory mutation was not rescanned");
    check(registration.get()==1,"concurrent registration failed");
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService recovered_auth(recovered);
    check(recovered_auth.status("Artificial").version==2,"backup missed a completed login");
    bool absent=false;try{recovered_auth.status("NewArtificial");}catch(const Error&){absent=true;}
    check(absent,"backup mixed a later registration into earlier membership");
    check(auth.status("NewArtificial").version==1,"live registration missing");
    // A killed scanner must release the membership flock so the next registration can commit.
    int pipefd[2];check(pipe(pipefd)==0,"pipe failed");
    const auto child=fork();check(child>=0,"fork failed");
    if(child==0){
      close(pipefd[0]);notify_fd=pipefd[1];armed.store(true);released.store(false);
      try{auth.backup(base/"aborted-backup",base/"aborted-key");}catch(...){}
      _exit(90);
    }
    close(pipefd[1]);
    pollfd event{pipefd[0],POLLIN,0};
    const int polled=poll(&event,1,5000);
    char signal=0;
    const auto n=polled==1?read(pipefd[0],&signal,1):-1;
    close(pipefd[0]);
    if(n!=1||signal!='x'){kill(child,SIGKILL);waitpid(child,nullptr,0);throw Error("child did not reach temp scan");}
    kill(child,SIGKILL);
    check(waitpid(child,nullptr,0)==child,"child wait failed");
    check(auth.register_user("AfterAbort",password,factor).version==1,"aborted scan stranded membership lock");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"aborted scan stranded store lock");
    flood.store(true);
    bool bounded=false;
    try{auth.backup(base/"flood-backup",base/"flood-key");}catch(const Error&){bounded=true;}
    flood.store(false);
    check(bounded,"unbounded synthetic temp enumeration was accepted");
    check(!std::filesystem::exists(base/"flood-backup")&&!std::filesystem::exists(base/"flood-key"),
          "oversized enumeration produced recovery material");
    std::cout<<"temp scan lock: login_ms="<<login_ms<<"; registration consistent; process abort passed\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception& e){
    released.store(true);armed.store(false);
    std::cerr<<"temp scan lock: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);return 1;
  }
}
