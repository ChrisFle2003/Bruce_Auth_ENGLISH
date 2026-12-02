#include "bruce/auth/auth.hpp"
#include <atomic>
#include <chrono>
#include <cstdarg>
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
thread_local bool backup_thread=false;
std::atomic<bool> armed=false,waiting=false,released=false;
int notify_fd=-1;
LocalSecretStore* injection_store=nullptr;
std::atomic<int> injection_remaining=0,injection_count=0;
std::atomic<bool> injection_failed=false;
thread_local bool injecting=false;
void check(bool value,const char* why){if(!value)throw Error(why);}
}
extern "C" int __real_openat(int,const char*,int,...);
extern "C" int __wrap_openat(int dir,const char* path,int flags,...){
  if(backup_thread&&!injecting&&injection_store&&std::string_view(path).starts_with("u-")&&
     injection_remaining.load()>0){
    injecting=true;injection_remaining--;
    try{
      auto t=injection_store->transaction();auto old=t->load_user("Synthetic");
      UserState next;next.version=old->version+1;next.seed=random_key();
      t->commit("Synthetic",next);injection_count++;
    }catch(...){injection_failed.store(true);}
    injecting=false;
  }
  if(backup_thread&&std::string_view(path).starts_with("u-")&&armed.exchange(false)){
    waiting.store(true);
    if(notify_fd>=0){char signal='x';(void)write(notify_fd,&signal,1);while(true)pause();}
    while(!released.load())std::this_thread::yield();
  }
  if(flags&O_CREAT){va_list args;va_start(args,flags);auto mode=va_arg(args,int);va_end(args);return __real_openat(dir,path,flags,mode);}
  return __real_openat(dir,path,flags);
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-active-capture-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    std::exception_ptr backup_error;
    armed.store(true);
    std::thread backup([&]{backup_thread=true;try{auth.backup(base/"backup",base/"key");}catch(...){backup_error=std::current_exception();}});
    auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!waiting.load()&&std::chrono::steady_clock::now()<until)std::this_thread::yield();
    if(!waiting.load()){released.store(true);backup.join();throw Error("active capture was not reached");}
    auto status=std::async(std::launch::async,[&]{return auth.status("Artificial").version;});
    const bool status_ready=status.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    if(!status_ready){released.store(true);backup.join();throw Error("active capture held the global lock");}
    check(status.get()==1,"status saw an unexpected version");
    auto login=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
    const bool login_ready=login.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    bool second_ready=false;
    std::future<LoginResult> second;
    if(login_ready){
      check(login.get()==LoginResult::advanced,"first concurrent login failed");
      second=std::async(std::launch::async,[&]{return auth.authenticate_and_advance("Artificial",password,factor);});
      second_ready=second.wait_for(std::chrono::seconds(2))==std::future_status::ready;
    }
    released.store(true);backup.join();
    check(login_ready&&second_ready,"active capture blocked repeated valid logins");
    check(second.get()==LoginResult::advanced,"second concurrent login failed");
    if(backup_error)std::rethrow_exception(backup_error);
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService recovered_auth(recovered);
    check(recovered_auth.status("Artificial").version==3,"backup missed completed logins");
    int pipefd[2];check(pipe(pipefd)==0,"pipe failed");
    auto child=fork();check(child>=0,"fork failed");
    if(child==0){
      close(pipefd[0]);notify_fd=pipefd[1];backup_thread=true;armed.store(true);waiting.store(false);released.store(false);
      try{auth.backup(base/"aborted-backup",base/"aborted-key");}catch(...){}
      _exit(90);
    }
    close(pipefd[1]);pollfd event{pipefd[0],POLLIN,0};
    auto polled=poll(&event,1,5000);char signal=0;
    auto n=polled==1?read(pipefd[0],&signal,1):-1;close(pipefd[0]);
    if(n!=1||signal!='x'){kill(child,SIGKILL);waitpid(child,nullptr,0);throw Error("child did not reach active capture");}
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"first post-capture login failed");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"second post-capture login failed");
    kill(child,SIGKILL);check(waitpid(child,nullptr,0)==child,"child wait failed");
    check(auth.status("Artificial").version==5,"aborted backup changed active version");
    check(!std::filesystem::exists(base/"aborted-key")&&!std::filesystem::exists(base/"aborted-backup"),
          "aborted capture published recovery material");
    auth.backup(base/"after-abort-backup",base/"after-abort-key");
    Paths after_abort{base/"after-abort-db",base/"after-abort-secret"};
    LocalSecretStore::restore(after_abort,base/"after-abort-backup",base/"after-abort-key");
    LocalSecretStore after_store(after_abort);AuthService after_auth(after_store);
    check(after_auth.status("Artificial").version==5,"post-abort backup lost logins");
    {
      auto t=store.transaction();UserState first;first.version=1;first.seed=random_key();
      t->commit("Synthetic",first);
    }
    injection_store=&store;injection_remaining.store(100);
    bool controlled=false;
    backup_thread=true;
    try{auth.backup(base/"changing-backup",base/"changing-key");}
    catch(const Error& e){controlled=std::string_view(e.what())=="active records changed repeatedly during snapshot";}
    backup_thread=false;injection_store=nullptr;injection_remaining.store(0);
    check(!injection_failed.load()&&injection_count.load()>=8,"repeated active changes were not injected");
    check(controlled,"repeated active changes did not produce controlled backup rejection");
    check(!std::filesystem::exists(base/"changing-backup")&&!std::filesystem::exists(base/"changing-key"),
          "rejected backup emitted recovery material");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,
          "rejected backup stranded user access");
    auth.backup(base/"stable-backup",base/"stable-key");
    Paths stable{base/"stable-db",base/"stable-secret"};
    LocalSecretStore::restore(stable,base/"stable-backup",base/"stable-key");
    LocalSecretStore stable_store(stable);AuthService stable_auth(stable_store);
    check(stable_auth.status("Artificial").version==6,"stable backup lost user state");
    std::cout<<"active capture lock: status, repeated changes="<<injection_count.load()<<", restore and abort passed\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception&e){
    released.store(true);
    std::cerr<<"active capture lock: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);return 1;
  }
}
