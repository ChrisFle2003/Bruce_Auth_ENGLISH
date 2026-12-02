#include "bruce/auth/auth.hpp"
#include <cerrno>
#include <filesystem>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace bruce::auth;
static int fail_at=0, calls=0;
static bool crash=false;
static int io_mode=0, written_fd=-1;
extern "C" ssize_t __real_write(int,const void*,size_t);
extern "C" int __real_renameat(int,const char*,int,const char*);
extern "C" int __real_close(int);
extern "C" ssize_t __wrap_write(int fd,const void* data,size_t n){
  if(io_mode==1){
    io_mode=0;
    errno=EIO;
    return -1;
  }
  if(io_mode==4&&n>1){
    io_mode=0;
    return __real_write(fd,data,n/2);
  }
  if(io_mode==3)written_fd=fd;
  return __real_write(fd,data,n);
}
extern "C" int __wrap_renameat(int a,const char*b,int c,const char*d){
  if(io_mode==2){
    io_mode=0;
    errno=EIO;
    return -1;
  }
  return __real_renameat(a,b,c,d);
}
extern "C" int __wrap_close(int fd){
  int r=__real_close(fd);
  if(io_mode==3&&fd==written_fd){
    io_mode=0;
    written_fd=-1;
    errno=EIO;
    return -1;
  }
  return r;
}
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd){
  if(fail_at&&++calls==fail_at){
    if(crash)_exit(77);
    errno=EIO;
    return -1;
  }
  return __real_fsync(fd);
}
void check(bool v){
  if(!v)throw Error("fault assertion failed");
}
int main(){
  char temp[]="/tmp/bruce-faults-XXXXXX";
  auto dir=mkdtemp(temp);
  if(!dir)return 1;
  std::filesystem::path base(dir);
  try{
    Digest factor{};
    auto password=bytes("password");
    for(bool kill:{
      false,true
    })for(int point=1;point<=4;++point){
      auto prefix=std::to_string(kill)+"-"+std::to_string(point);
      Paths paths{
        base/(prefix+"db"),base/(prefix+"secret")
      };
      LocalSecretStore::initialize(paths);
      LocalSecretStore store(paths);
      AuthService auth(store);
      auth.register_user("Alice",password,factor);
      pid_t pid=fork();
      check(pid>=0);
      if(pid==0){
        fail_at=point;
        calls=0;
        crash=kill;
        try{
          auth.authenticate_and_advance("Alice",password,factor);
          _exit(90);
        }
        catch(const CommitUnclear&){
          _exit(3);
        }
        catch(const Error&){
          _exit(1);
        }
      }
      int status=0;
      check(waitpid(pid,&status,0)==pid&&WIFEXITED(status));
      check(WEXITSTATUS(status)==(kill?77:point==4?3:1));
      const auto expected=point==4?2u:1u;
      check(auth.status("Alice").version==expected);
      check(auth.authenticate_and_advance("Alice",password,factor)==LoginResult::advanced);
      check(auth.status("Alice").version==expected+1);
    }
    for(int mode=1;mode<=4;++mode){
      auto prefix="io-"+std::to_string(mode);
      Paths paths{
        base/(prefix+"db"),base/(prefix+"secret")
      };
      LocalSecretStore::initialize(paths);
      LocalSecretStore store(paths);
      AuthService auth(store);
      auth.register_user("Alice",password,factor);
      io_mode=mode;
      written_fd=-1;
      bool failed=false;
      try{
        auth.authenticate_and_advance("Alice",password,factor);
      }
      catch(const Error&){
        failed=true;
      }
      io_mode=0;
      check(failed==(mode!=4));
      check(auth.status("Alice").version==(mode==4?2u:1u));
    }
    // An uncertain transaction cannot perform additional reads or commits without reopening.
    Paths p{
      base/"unclear-db",base/"unclear-secret"
    };
    LocalSecretStore::initialize(p);
    LocalSecretStore store(p);
    AuthService auth(store);
    auth.register_user("Alice",password,factor);
    {
      auto t=store.transaction();
      auto next=*t->load_user("Alice");
      next.version=2;
      next.seed=random_key();
      next.salt=random_salt();
      next.verifier=verifier(t->root_key(),next.seed,"Alice",password,factor,2,next.salt);
      fail_at=4;
      calls=0;
      crash=false;
      bool unclear=false;
      try{
        t->commit("Alice",next);
      }
      catch(const CommitUnclear&){
        unclear=true;
      }
      fail_at=0;
      check(unclear);
      bool blocked=false;
      try{
        t->load_user("Alice");
      }
      catch(const Error&){
        blocked=true;
      }
      check(blocked);
    }
    check(auth.status("Alice").version==2);
    std::cout<<"faults: 8 process/failure boundaries and uncertain-commit quarantine passed\n";
  }
  catch(const std::exception&e){
    fail_at=0;
    std::cerr<<e.what()<<'\n';
    std::filesystem::remove_all(base);
    return 1;
  }
  std::filesystem::remove_all(base);
}
