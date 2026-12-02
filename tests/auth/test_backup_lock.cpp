#include "bruce/auth/auth.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <iostream>
#include <thread>
#include <unistd.h>
using namespace bruce::auth;
namespace {
std::atomic<bool> armed=false,waiting=false,released=false;
std::string key_path;
void check(bool value,const char* message){if(!value)throw Error(message);}
}
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd){
  if(armed.load(std::memory_order_acquire)){
    char link[64],target[4096];
    auto length=snprintf(link,sizeof(link),"/proc/self/fd/%d",fd);
    auto count=length>0?readlink(link,target,sizeof(target)-1):-1;
    if(count>0){
      target[count]=0;
      if(key_path==target){
        waiting.store(true,std::memory_order_release);
        while(!released.load(std::memory_order_acquire))std::this_thread::yield();
      }
    }
  }
  return __real_fsync(fd);
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-backup-lock-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};
    LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");Digest factor{};
    auth.register_user("Artificial",password,factor);
    key_path=(base/"key").string();
    std::exception_ptr backup_error;
    armed.store(true,std::memory_order_release);
    std::thread backup([&]{
      try{auth.backup(base/"backup",base/"key");}
      catch(...){backup_error=std::current_exception();}
    });
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!waiting.load(std::memory_order_acquire)&&std::chrono::steady_clock::now()<deadline)
      std::this_thread::yield();
    if(!waiting.load(std::memory_order_acquire)){
      released.store(true);backup.join();throw Error("backup never reached external key sync");
    }
    auto status=std::async(std::launch::async,[&]{return auth.status("Artificial").version;});
    const bool independent=status.wait_for(std::chrono::milliseconds(500))==std::future_status::ready;
    released.store(true,std::memory_order_release);
    backup.join();
    check(independent,"backup held the global store lock during external key sync");
    if(backup_error)std::rethrow_exception(backup_error);
    check(status.get()==1,"status changed during backup");
    Paths restored{base/"restored-db",base/"restored-secret"};
    LocalSecretStore::restore(restored,base/"backup",base/"key");
    LocalSecretStore recovered(restored);AuthService restored_auth(recovered);
    check(restored_auth.status("Artificial").version==1,"backup lost its snapshot");
    std::cout<<"backup lock: status remained available during blocked external sync\n";
    std::filesystem::remove_all(base);
    return 0;
  }catch(const std::exception& e){
    released.store(true);
    std::cerr<<"backup lock: "<<e.what()<<'\n';
    std::filesystem::remove_all(base);
    return 1;
  }
}
