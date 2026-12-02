#include "bruce/auth/auth.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <fcntl.h>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
using namespace bruce::auth;
using clock_type=std::chrono::steady_clock;
int main(){
 char path[]="/tmp/bruce-auth-artificial-history-XXXXXX";
 if(!mkdtemp(path))return 1;
 std::filesystem::path base(path);
 try{
  Paths p{base/"db",base/"secret"};LocalSecretStore::initialize(p);LocalSecretStore store(p);AuthService auth(store);
  auto pw=bytes("ARTIFICIAL-PASSWORD");Digest factor{};auth.register_user("Artificial",pw,factor);
  auto add=[&](int from,int to){auto t=store.transaction();for(int i=from;i<=to;++i){UserState s;s.version=i;s.seed=random_key();t->commit("ArtificialHistory",s);}};
  for(int target:{1,1000,5000}){
   if(target==1)add(1,1);else if(target==1000)add(2,1000);else add(1001,5000);
   std::atomic<bool> locked=false;double snapshot_ms=0;std::size_t size=0;
   std::thread worker([&]{auto t=store.transaction();locked.store(true,std::memory_order_release);auto start=clock_type::now();auto b=t->snapshot();snapshot_ms=std::chrono::duration<double,std::milli>(clock_type::now()-start).count();size=b.size();});
   while(!locked.load(std::memory_order_acquire))std::this_thread::yield();
   auto start=clock_type::now();auto version=auth.status("Artificial").version;
   auto wait_ms=std::chrono::duration<double,std::milli>(clock_type::now()-start).count();worker.join();
   rusage usage{};getrusage(RUSAGE_SELF,&usage);
   std::cout<<"history="<<target<<" snapshot_ms="<<snapshot_ms<<" status_lock_wait_ms="<<wait_ms<<" snapshot_bytes="<<size<<" peak_rss_kib="<<usage.ru_maxrss<<" alice_version="<<version<<std::endl;
  }
  Paths active_paths{base/"active-db",base/"active-secret"};
  LocalSecretStore::initialize(active_paths);LocalSecretStore active_store(active_paths);AuthService active_auth(active_store);
  {
   auto t=active_store.transaction();
   for(int i=0;i<1000;++i){UserState s;s.version=1;s.seed=random_key();t->commit("Synthetic"+std::to_string(i),s);}
  }
  std::atomic<bool> active_started=false;double active_snapshot_ms=0;
  std::thread active_worker([&]{auto t=active_store.transaction();active_started.store(true,std::memory_order_release);auto start=clock_type::now();(void)t->snapshot();active_snapshot_ms=std::chrono::duration<double,std::milli>(clock_type::now()-start).count();});
  while(!active_started.load(std::memory_order_acquire))std::this_thread::yield();
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  auto active_start=clock_type::now();auto active_version=active_auth.status("Synthetic0").version;
  auto active_status_ms=std::chrono::duration<double,std::milli>(clock_type::now()-active_start).count();active_worker.join();
  std::cout<<"active_users=1000 snapshot_ms="<<active_snapshot_ms<<" status_lock_wait_ms="<<active_status_ms<<" version="<<active_version<<std::endl;
  // An unrelated account and real secret directory scan isolate the temp-file cost.
  Paths temp_paths{base/"temp-db",base/"temp-secret"};
  LocalSecretStore::initialize(temp_paths);LocalSecretStore temp_store(temp_paths);AuthService temp_auth(temp_store);
  temp_auth.register_user("Artificial",pw,factor);
  for(int i=0;i<100000;++i){
   auto name=temp_paths.secrets/(".tmp-artificial-"+std::to_string(i));
   int fd=open(name.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
   if(fd<0)throw Error("cannot create artificial temp file");
   if(close(fd)!=0)throw Error("cannot close artificial temp file");
  }
  std::atomic<bool> scan_started=false;double snapshot_ms=0;
  std::thread worker([&]{auto t=temp_store.transaction();scan_started.store(true,std::memory_order_release);auto start=clock_type::now();(void)t->snapshot();snapshot_ms=std::chrono::duration<double,std::milli>(clock_type::now()-start).count();});
  while(!scan_started.load(std::memory_order_acquire))std::this_thread::yield();
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  auto start=clock_type::now();auto version=temp_auth.status("Artificial").version;
  auto wait_ms=std::chrono::duration<double,std::milli>(clock_type::now()-start).count();worker.join();
  std::cout<<"secret_temp_files=100000 snapshot_ms="<<snapshot_ms<<" status_lock_wait_ms="<<wait_ms<<" version="<<version<<std::endl;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';std::filesystem::remove_all(base);return 1;}
 std::filesystem::remove_all(base);
}
