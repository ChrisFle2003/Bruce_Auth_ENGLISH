#include "bruce/auth/auth.hpp"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <filesystem>
#include <iostream>
#include <poll.h>
#include <signal.h>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
using namespace bruce::auth;
namespace {
enum class Gate {none,created,locking,blocked};
Gate gate=Gate::none;
int notify_fd=-1;
std::atomic<bool> fail_create=false,fail_lock=false;
void check(bool value,const char* why){if(!value)throw Error(why);}
void notify_and_wait(){char c='x';(void)write(notify_fd,&c,1);while(true)pause();}
bool slot_fd(int fd){
  char path[80]{};auto proc="/proc/self/fd/"+std::to_string(fd);
  auto n=readlink(proc.c_str(),path,sizeof(path)-1);
  return n>0&&std::string_view(path,std::size_t(n)).ends_with(".kdf-0");
}
void killed_at(AuthService& auth,std::span<const Byte> password,const Digest& factor,Gate point,std::uint64_t version){
  int pipefd[2];check(pipe(pipefd)==0,"pipe failed");
  auto child=fork();check(child>=0,"fork failed");
  if(child==0){
    close(pipefd[0]);notify_fd=pipefd[1];gate=point;
    if(point==Gate::created)umask(0777);
    try{(void)auth.authenticate_and_advance("Artificial",password,factor);}catch(...){}
    _exit(90);
  }
  close(pipefd[1]);pollfd event{pipefd[0],POLLIN,0};
  auto ready=poll(&event,1,5000);char signal=0;
  auto n=ready==1?read(pipefd[0],&signal,1):-1;close(pipefd[0]);
  if(n!=1||signal!='x'){kill(child,SIGKILL);waitpid(child,nullptr,0);throw Error("child did not reach slot boundary");}
  if(point==Gate::blocked)usleep(100000);
  kill(child,SIGKILL);check(waitpid(child,nullptr,0)==child,"child wait failed");
  check(auth.status("Artificial").version==version,"aborted login advanced the version");
}
}
extern "C" int __real_openat(int,const char*,int,...);
extern "C" int __wrap_openat(int dir,const char* name,int flags,...){
  if(std::string_view(name).starts_with(".tmp-kdf-")&&fail_create.exchange(false)){errno=EIO;return -1;}
  int fd;
  if(flags&O_CREAT){va_list args;va_start(args,flags);auto mode=va_arg(args,int);va_end(args);fd=__real_openat(dir,name,flags,mode);}
  else fd=__real_openat(dir,name,flags);
  if(fd>=0&&notify_fd>=0&&gate==Gate::created&&
     (std::string_view(name)==".kdf-0"||std::string_view(name).starts_with(".tmp-kdf-"))&&
     (flags&O_CREAT))notify_and_wait();
  return fd;
}
extern "C" int __real_flock(int,int);
extern "C" int __wrap_flock(int fd,int operation){
  if(notify_fd<0&&slot_fd(fd)&&(operation&LOCK_NB)&&fail_lock.exchange(false)){errno=EIO;return -1;}
  if(notify_fd>=0&&slot_fd(fd)&&gate==Gate::locking&&(operation&LOCK_NB))notify_and_wait();
  if(notify_fd>=0&&slot_fd(fd)&&gate==Gate::blocked&&operation==LOCK_EX){char c='x';(void)write(notify_fd,&c,1);}
  return __real_flock(fd,operation);
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-slot-crash-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    check(std::filesystem::remove(paths.secrets/".kdf-0"),"cannot reset synthetic slot");
    killed_at(auth,password,factor,Gate::created,1);
    check(!std::filesystem::exists(paths.secrets/".kdf-0"),"unprotected slot was published");
    auto recovery_start=std::chrono::steady_clock::now();
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"aborted slot creation locked out user");
    auto recovery_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-recovery_start).count();
    check(auth.status("Artificial").version==2,"post-creation login lost advancement");
    killed_at(auth,password,factor,Gate::locking,2);
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"aborted slot lock stranded a slot");
    check(auth.status("Artificial").version==3,"post-lock login lost advancement");
    int first=open((paths.secrets/".kdf-0").c_str(),O_RDWR|O_CLOEXEC);
    int second=open((paths.secrets/".kdf-1").c_str(),O_RDWR|O_CLOEXEC);
    check(first>=0&&second>=0,"cannot open artificial slots");
    check(flock(first,LOCK_EX|LOCK_NB)==0&&flock(second,LOCK_EX|LOCK_NB)==0,"cannot hold artificial slots");
    killed_at(auth,password,factor,Gate::blocked,3);
    close(first);close(second);
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"aborted slot waiter stranded a slot");
    check(auth.status("Artificial").version==4,"post-wait login lost advancement");
    check(std::filesystem::remove(paths.secrets/".kdf-0"),"cannot reset synthetic slot for injection");
    fail_create.store(true);
    bool rejected=false;
    try{(void)auth.authenticate_and_advance("Artificial",password,factor);}catch(const Error&){rejected=true;}
    check(rejected&&auth.status("Artificial").version==4,"slot creation error changed active state");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"slot creation error stranded login");
    fail_lock.store(true);rejected=false;
    try{(void)auth.authenticate_and_advance("Artificial",password,factor);}catch(const Error&){rejected=true;}
    check(rejected&&auth.status("Artificial").version==5,"slot lock error changed active state");
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"slot lock error stranded login");
    auth.backup(base/"backup",base/"key");
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService recovered_auth(recovered);
    check(recovered_auth.status("Artificial").version==6,"backup after slot faults was inconsistent");
    std::cout<<"slot crash: recovery_login_ms="<<recovery_ms<<"; creation, locking, waiting, errors and recovery passed\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception&e){
    std::cerr<<"slot crash: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);return 1;
  }
}
