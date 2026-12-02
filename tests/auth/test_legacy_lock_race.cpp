#include "bruce/auth/auth.hpp"
#include <cerrno>
#include <cstdarg>
#include <filesystem>
#include <iostream>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifndef SYS_fchmodat2
int main(){return 77;}
#else
using namespace bruce::auth;
namespace {
std::filesystem::path slot, held, outside;
bool swap_once=false;
void check(bool value,const char* why){if(!value)throw Error(why);}
}
extern "C" long __real_syscall(long,...);
extern "C" long __wrap_syscall(long nr,...){
  va_list args;
  va_start(args,nr);
  if(nr==SYS_fchmodat2){
    int fd=va_arg(args,int);
    const char* name=va_arg(args,const char*);
    int mode=va_arg(args,int);
    int flags=va_arg(args,int);
    va_end(args);
    if(swap_once){
      swap_once=false;
      if(rename(slot.c_str(),held.c_str())!=0)return -1;
      if(symlink(outside.c_str(),slot.c_str())!=0)return -1;
    }
    return __real_syscall(nr,fd,name,mode,flags);
  }
  va_end(args);
  errno=ENOSYS;
  return -1;
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-legacy-race-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};
    LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    slot=paths.secrets/".kdf-0";
    held=base/"held";
    outside=base/"outside";
    if(!std::filesystem::exists(slot)){
      int fd=::open(slot.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
      check(fd>=0,"cannot create synthetic slot");close(fd);
    }
    int fd=::open(outside.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    check(fd>=0,"cannot create outside file");close(fd);
    check(chmod(slot.c_str(),0000)==0&&chmod(outside.c_str(),0000)==0,"cannot prepare permissions");
    swap_once=true;
    bool rejected=false;
    try{(void)auth.authenticate_and_advance("Artificial",password,factor);}catch(const Error&){rejected=true;}
    check(rejected&&auth.status("Artificial").version==1,"race changed active version");
    struct stat st{};
    check(stat(outside.c_str(),&st)==0&&(st.st_mode&0777)==0000,"symlink target permissions changed");
    check(std::filesystem::is_symlink(slot),"race did not replace slot name");
    std::filesystem::remove(slot);
    std::filesystem::rename(held,slot);
    check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"recovery after race failed");
    check(auth.status("Artificial").version==2,"recovery version wrong");
    std::cout<<"legacy lock race: held inode repaired; substituted symlink rejected\n";
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception& e){
    std::cerr<<"legacy lock race: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);return 1;
  }
}
#endif
