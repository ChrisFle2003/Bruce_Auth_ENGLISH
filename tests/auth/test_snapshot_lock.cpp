#include "bruce/auth/auth.hpp"
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
using namespace bruce::auth;
namespace {
std::string predecessor;
std::atomic<bool> armed=false,waiting=false,released=false;
int notify_fd=-1;
void check(bool value,const char* message){if(!value)throw Error(message);}
}
extern "C" int __real_openat(int,const char*,int,...);
extern "C" int __wrap_openat(int dir,const char* path,int flags,...){
  if(armed.load(std::memory_order_acquire)&&predecessor==path){
    waiting.store(true,std::memory_order_release);
    if(notify_fd>=0){char signal='x';(void)write(notify_fd,&signal,1);while(true)pause();}
    while(!released.load(std::memory_order_acquire))std::this_thread::yield();
  }
  if(flags&O_CREAT){
    va_list args;va_start(args,flags);auto mode=va_arg(args,int);va_end(args);
    return __real_openat(dir,path,flags,mode);
  }
  return __real_openat(dir,path,flags);
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-snapshot-lock-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    const auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    {
      auto t=store.transaction();UserState s;s.version=1;s.seed=random_key();t->commit("SyntheticHistory",s);
    }
    for(const auto& item:std::filesystem::directory_iterator(paths.db))
      if(item.path().filename().string().starts_with("r-")){
        // The first version of SyntheticHistory is found by reading its public user field.
        std::ifstream input(item.path(),std::ios::binary);
        std::string data(std::istreambuf_iterator<char>(input),{});
        if(data.find("SyntheticHistory")!=std::string::npos)predecessor=item.path().filename();
      }
    check(!predecessor.empty(),"synthetic predecessor not found");
    {
      auto t=store.transaction();UserState s;s.version=2;s.seed=random_key();t->commit("SyntheticHistory",s);
    }
    std::exception_ptr backup_error;
    armed.store(true,std::memory_order_release);
    std::thread backup([&]{try{auth.backup(base/"backup",base/"key");}catch(...){backup_error=std::current_exception();}});
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!waiting.load(std::memory_order_acquire)&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
    if(!waiting.load(std::memory_order_acquire)){released.store(true);backup.join();throw Error("history read was not reached");}
    auto login=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    const bool independent=login.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    released.store(true,std::memory_order_release);
    backup.join();armed.store(false);
    check(independent,"history walk held the global store lock");
    if(backup_error)std::rethrow_exception(backup_error);
    check(login.get()==LoginResult::advanced,"concurrent login failed");
    check(auth.status("Artificial").version==2,"live login did not advance");
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService recovered_auth(recovered);
    check(recovered_auth.status("Artificial").version==1,"snapshot mixed old and new states");
    // Killing a process during the unlocked predecessor read must not strand a store lock.
    int pipefd[2];check(pipe(pipefd)==0,"pipe failed");
    auto child=fork();check(child>=0,"fork failed");
    if(child==0){
      close(pipefd[0]);notify_fd=pipefd[1];armed.store(true);released.store(false);
      try{auth.backup(base/"aborted-backup",base/"aborted-key");}catch(...){}
      _exit(90);
    }
    close(pipefd[1]);char signal=0;
    auto n=read(pipefd[0],&signal,1);close(pipefd[0]);
    check(n==1&&signal=='x',"child did not reach predecessor read");
    kill(child,SIGKILL);int status=0;check(waitpid(child,&status,0)==child,"child wait failed");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,
          "aborted snapshot stranded the store lock");
    check(auth.status("Artificial").version==3,"post-abort login did not advance");
    // The unlocked predecessor walk must still reject tampering before backup output exists.
    {
      std::fstream file(paths.db/predecessor,std::ios::in|std::ios::out|std::ios::binary);
      check(file.good(),"cannot open synthetic predecessor");
      file.seekg(-1,std::ios::end);char tail=0;file.get(tail);
      file.seekp(-1,std::ios::end);file.put(static_cast<char>(tail^1));
      check(file.good(),"cannot alter synthetic predecessor");
    }
    bool rejected=false;
    try{auth.backup(base/"tampered-backup",base/"tampered-key");}catch(const Error&){rejected=true;}
    check(rejected,"tampered predecessor was accepted");
    check(!std::filesystem::exists(base/"tampered-backup")&&!std::filesystem::exists(base/"tampered-key"),
          "tampered predecessor produced recovery material");
    check(auth.status("Artificial").version==3,"tampered unrelated predecessor blocked login");
    std::cout<<"snapshot lock: concurrent login, consistent restore, abort and tamper passed\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception& e){
    released.store(true);armed.store(false);
    std::cerr<<"snapshot lock: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);return 1;
  }
}
