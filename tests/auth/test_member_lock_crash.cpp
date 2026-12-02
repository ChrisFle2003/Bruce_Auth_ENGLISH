#include "bruce/auth/auth.hpp"
#include <chrono>
#include <cstdarg>
#include <filesystem>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
using namespace bruce::auth;
namespace {
int notify_fd=-1;
void check(bool value,const char* why){if(!value)throw Error(why);}
}
extern "C" int __real_openat(int,const char*,int,...);
extern "C" int __wrap_openat(int dir,const char* name,int flags,...){
  int fd;
  if(flags&O_CREAT){va_list args;va_start(args,flags);auto mode=va_arg(args,int);va_end(args);fd=__real_openat(dir,name,flags,mode);}
  else fd=__real_openat(dir,name,flags);
  auto n=std::string_view(name);
  if(fd>=0&&notify_fd>=0&&(flags&O_CREAT)&&(n==".members.lock"||n.starts_with(".tmp-member-"))){
    char signal='x';(void)write(notify_fd,&signal,1);while(true)pause();
  }
  return fd;
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-member-crash-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    check(std::filesystem::remove(paths.secrets/".members.lock"),"cannot reset artificial membership lock");
    int pipefd[2];check(pipe(pipefd)==0,"pipe failed");
    auto child=fork();check(child>=0,"fork failed");
    if(child==0){
      close(pipefd[0]);notify_fd=pipefd[1];umask(0777);
      try{auth.backup(base/"aborted-backup",base/"aborted-key");}catch(...){}
      _exit(90);
    }
    close(pipefd[1]);pollfd event{pipefd[0],POLLIN,0};
    auto polled=poll(&event,1,5000);char signal=0;
    auto count=polled==1?read(pipefd[0],&signal,1):-1;close(pipefd[0]);
    if(count!=1||signal!='x'){kill(child,SIGKILL);waitpid(child,nullptr,0);throw Error("child did not reach membership creation");}
    kill(child,SIGKILL);check(waitpid(child,nullptr,0)==child,"child wait failed");
    check(!std::filesystem::exists(base/"aborted-backup")&&!std::filesystem::exists(base/"aborted-key"),
          "aborted snapshot published recovery material");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"aborted membership creation blocked login");
    auto recovery_start=std::chrono::steady_clock::now();
    auth.backup(base/"backup",base/"key");
    auto recovery_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-recovery_start).count();
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService recovered_auth(recovered);
    check(recovered_auth.status("Artificial").version==2,"backup after membership crash was inconsistent");
    std::cout<<"membership crash: recovery_backup_ms="<<recovery_ms<<"; backup recovered after interrupted lock creation\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception&e){std::cerr<<"membership crash: "<<e.what()<<'\n';std::filesystem::remove_all(base);return 1;}
}
