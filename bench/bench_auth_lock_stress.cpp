#include "bruce/auth/auth.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <sys/resource.h>
#include <thread>
#include <vector>
#include <unistd.h>
using namespace bruce::auth;
using Clock=std::chrono::steady_clock;
namespace {
void check(bool value,const char* why){if(!value)throw Error(why);}
double ms(Clock::time_point start){return std::chrono::duration<double,std::milli>(Clock::now()-start).count();}
bool stale(const Error& e){return std::string_view(e.what())=="authentication state changed repeatedly; retry later";}
}
int main(){
  char pattern[]="/tmp/bruce-auth-artificial-lock-stress-XXXXXX";
  if(!mkdtemp(pattern))return 1;
  std::filesystem::path base(pattern);
  try{
    Paths paths{base/"db",base/"secret"};LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    auto password=bytes("ARTIFICIAL-PASSWORD");auto wrong=bytes("ARTIFICIAL-WRONG");Digest factor{};
    auth.register_user("Artificial",password,factor);
    constexpr int rounds=12;
    std::array<std::string,7> errors{};
    std::atomic<bool> go=false;
    std::atomic<bool> stop_status=false;
    std::atomic<int> valid_done=0,invalid_done=0,registrations=0,backup_ok=0,backup_rejected=0,stale_retries=0;
    std::atomic<int> status_calls=0;
    std::atomic<double> status_max_ms=0,backup_max_ms=0;
    std::vector<std::thread> workers;
    auto launch=[&](int id,auto work){
      workers.emplace_back([&,id,work]{
        while(!go.load(std::memory_order_acquire))std::this_thread::yield();
        try{work();}catch(const std::exception& e){errors[id]=e.what();}
      });
    };
    for(int id=0;id<2;++id)launch(id,[&,id]{
      for(int i=0;i<rounds;++i){
        bool done=false;
        for(int retry=0;retry<20&&!done;++retry){
          try{check(auth.authenticate_and_advance("Artificial",password,factor)==LoginResult::advanced,"valid login rejected");done=true;valid_done++;}
          catch(const Error& e){if(!stale(e))throw;stale_retries++;}
        }
        check(done,"valid login exceeded retry budget");
      }
    });
    for(int id=2;id<4;++id)launch(id,[&]{
      for(int i=0;i<rounds;++i){
        try{check(auth.authenticate_and_advance("Artificial",wrong,factor)==LoginResult::rejected,"invalid login accepted");invalid_done++;}
        catch(const Error& e){if(!stale(e))throw;stale_retries++;}
      }
    });
    launch(4,[&]{for(int i=0;i<rounds;++i){auto name="StressUser"+std::to_string(i);check(auth.register_user(name,password,factor).version==1,"registration failed");registrations++;}});
    launch(5,[&]{
      for(int i=0;i<rounds;++i){
        auto out=base/("backup-"+std::to_string(i)),key=base/("key-"+std::to_string(i));
        auto started=Clock::now();
        try{
          auth.backup(out,key);
          Paths restored{base/("restore-db-"+std::to_string(i)),base/("restore-secret-"+std::to_string(i))};
          LocalSecretStore::restore(restored,out,key);
          LocalSecretStore rs(restored);AuthService ra(rs);
          auto version=ra.status("Artificial").version;
          check(version>=1&&version<=1+2*rounds,"backup restored impossible version");
          backup_ok++;
        }catch(const Error& e){
          if(std::string_view(e.what())!="active records changed repeatedly during snapshot"&&
             std::string_view(e.what())!="secret directory changed repeatedly during snapshot")throw;
          check(!std::filesystem::exists(out)&&!std::filesystem::exists(key),"rejected backup emitted recovery material");
          backup_rejected++;
        }
        auto elapsed=ms(started);auto old=backup_max_ms.load();
        while(elapsed>old&&!backup_max_ms.compare_exchange_weak(old,elapsed)){}
      }
    });
    launch(6,[&]{while(!stop_status.load()){
      auto start=Clock::now();auto v=auth.status("Artificial").version;
      check(v>=1&&v<=1+2*rounds,"status saw impossible version");
      auto elapsed=ms(start);auto old=status_max_ms.load();
      while(elapsed>old&&!status_max_ms.compare_exchange_weak(old,elapsed)){}
      status_calls++;std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }});
    auto start=Clock::now();go.store(true,std::memory_order_release);
    for(std::size_t i=0;i+1<workers.size();++i)workers[i].join();
    stop_status.store(true);workers.back().join();
    for(auto& error:errors)check(error.empty(),error.c_str());
    check(valid_done==2*rounds&&registrations==rounds,"stress operations were lost");
    check(auth.status("Artificial").version==1+valid_done,"valid logins did not advance exactly once");
    for(int i=0;i<rounds;++i)check(auth.status("StressUser"+std::to_string(i)).version==1,"registered user missing");
    check(backup_ok+backup_rejected==rounds,"backup outcomes missing");
    rusage usage{};getrusage(RUSAGE_SELF,&usage);
    std::cout<<"wall_ms="<<ms(start)<<" status_calls="<<status_calls<<" status_max_ms="<<status_max_ms.load()
             <<" backup_max_ms="<<backup_max_ms.load()
             <<" peak_rss_kib="<<usage.ru_maxrss<<" valid="<<valid_done<<" invalid_rejected="<<invalid_done
             <<" registered="<<registrations<<" backup_ok="<<backup_ok<<" backup_rejected="<<backup_rejected
             <<" stale_retries="<<stale_retries<<" final_version="<<auth.status("Artificial").version<<'\n';
    std::filesystem::remove_all(base);return 0;
  }catch(const std::exception&e){std::cerr<<"lock stress: "<<e.what()<<'\n';std::filesystem::remove_all(base);return 1;}
}
