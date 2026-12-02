#include "bruce/auth/auth.hpp"
#include <array>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <signal.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using namespace bruce::auth;
namespace fs = std::filesystem;
namespace {
enum class Io { sync, write, rename, count };
enum class Mode { count, fail, crash, partial };
struct Injection {
  bool armed=false, fired=false, remainder=false;
  Io selected=Io::sync;
  Mode mode=Mode::count;
  int point=0;
  std::array<int,3> calls{};
} injection;

bool intercept(Io io) {
  if(!injection.armed)return false;
  const auto call=++injection.calls[static_cast<unsigned>(io)];
  if(injection.mode==Mode::count||io!=injection.selected||call!=injection.point)return false;
  injection.fired=true;
  if(injection.mode==Mode::crash)_exit(77);
  errno=EIO;
  return true;
}
void check(bool value,const std::string& message) {
  if(!value)throw Error(message);
}
template<class F> void rejects(F&& f,const std::string& message) {
  bool rejected=false;
  try { f(); } catch(const Error&) { rejected=true; }
  check(rejected,message);
}
struct Temp {
  fs::path path;
  Temp() {
    char name[]="/tmp/bruce-lifecycle-XXXXXX";
    const auto p=mkdtemp(name);
    check(p!=nullptr,"mkdtemp failed");
    path=p;
  }
  ~Temp() { std::error_code ec;fs::remove_all(path,ec); }
};
Paths paths(const fs::path& dir) { return {dir/"db",dir/"secret"}; }
void clone_store(const Paths& source,const Paths& dest) {
  fs::copy(source.db,dest.db,fs::copy_options::recursive);
  fs::copy(source.secrets,dest.secrets,fs::copy_options::recursive);
}
Bytes read_file(const fs::path& path) {
  std::ifstream input(path,std::ios::binary);
  check(bool(input),"cannot read test output");
  return Bytes(std::istreambuf_iterator<char>(input),{});
}
int wait_child(pid_t pid) {
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
  int status=0;
  for(;;) {
    const auto result=waitpid(pid,&status,WNOHANG);
    if(result==pid) {
      check(WIFEXITED(status),"fault child died from an unexpected signal");
      return WEXITSTATUS(status);
    }
    if(result<0&&errno!=EINTR)throw Error("waitpid failed");
    if(std::chrono::steady_clock::now()>=deadline) {
      kill(pid,SIGKILL);
      while(waitpid(pid,&status,0)<0&&errno==EINTR) {}
      throw Error("fault child timed out");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}
bool active(const Paths& p) {
  try { LocalSecretStore store(p);auto transaction=store.transaction();return true; }
  catch(const Error&) { return false; }
}
void valid_snapshot(const Paths& p) {
  LocalSecretStore store(p);
  AuthService auth(store);
  check(auth.status("Alice").version==1,"source credential version changed");
  check(auth.status("StorageFixture").version==1,"fixture was partially restored");
  auto transaction=store.transaction();
  check(!transaction->snapshot().empty(),"snapshot validation failed");
}
void usable_login(const Paths& p,const std::string& user) {
  LocalSecretStore store(p);
  AuthService auth(store);
  check(auth.authenticate_and_advance(user,bytes("artificial-test-password"),Digest{})==LoginResult::advanced,
        "durable credential cannot log in: "+user);
  check(auth.status(user).version==2,"credential did not advance exactly once");
}
enum class Operation { initialize, registration, backup, restore };
const char* name(Operation operation) {
  switch(operation) {
    case Operation::initialize:return "initialize";
    case Operation::registration:return "register";
    case Operation::backup:return "backup";
    case Operation::restore:return "restore";
  }
  return "unknown";
}
struct Case {
  fs::path dir;
  Paths store;
  Operation operation;
  fs::path archive,key;
};
Case prepare(const fs::path& dir,Operation operation,const Paths& fixture,
             const fs::path& archive,const fs::path& key) {
  fs::create_directory(dir);
  Case result{dir,paths(dir),operation,archive,key};
  if(operation==Operation::registration||operation==Operation::backup)clone_store(fixture,result.store);
  return result;
}
void perform(const Case& test) {
  switch(test.operation) {
    case Operation::initialize:LocalSecretStore::initialize(test.store);break;
    case Operation::restore:LocalSecretStore::restore(test.store,test.archive,test.key);break;
    case Operation::registration: {
      LocalSecretStore store(test.store);AuthService auth(store);
      auth.register_user("Bob",bytes("artificial-test-password"),Digest{});
      break;
    }
    case Operation::backup: {
      LocalSecretStore store(test.store);AuthService auth(store);
      auth.backup(test.dir/"export",test.dir/"export-key");
      break;
    }
  }
}
void verify(const Case& test,Io io,int point,int last_sync,bool partial) {
  // The final directory fsync occurs after the only activation rename. At that
  // boundary an operation can be visible even when durability is uncertain.
  const bool committed=!partial&&io==Io::sync&&point==last_sync;
  if(test.operation==Operation::initialize) {
    check(active(test.store)==committed,"incomplete initialization became active");
    if(committed) {
      LocalSecretStore store(test.store);AuthService auth(store);
      auth.register_user("Probe",bytes("artificial-test-password"),Digest{});
      usable_login(test.store,"Probe");
    }
    return;
  }
  if(test.operation==Operation::restore) {
    check(active(test.store)==committed,"incomplete restore became active");
    if(committed) { valid_snapshot(test.store);usable_login(test.store,"Alice"); }
    return;
  }
  valid_snapshot(test.store);
  if(test.operation==Operation::registration) {
    LocalSecretStore store(test.store);AuthService auth(store);
    if(committed) {
      check(auth.status("Bob").version==1,"committed registration has wrong version");
      usable_login(test.store,"Bob");
    } else {
      rejects([&]{auth.status("Bob");},"failed registration became active");
      check(auth.authenticate_and_advance("Bob",bytes("artificial-test-password"),Digest{})==LoginResult::rejected,
            "partial registration authenticated");
    }
    // Incomplete public records must not poison the surviving credential.
    auth.backup(test.dir/"survivor-backup",test.dir/"survivor-key");
    const Paths survivor{test.dir/"survivor-db",test.dir/"survivor-secret"};
    LocalSecretStore::restore(survivor,test.dir/"survivor-backup",test.dir/"survivor-key");
    valid_snapshot(survivor);
    usable_login(test.store,"Alice");
    return;
  }
  const auto out=test.dir/"export",key=test.dir/"export-key";
  if(fs::exists(key))check(fs::file_size(key)<=32,"partial recovery key has unexpected size");
  if(fs::exists(out))check(fs::exists(key)&&fs::file_size(key)==32,
                           "backup became available before its complete key");
  const Paths recovered{test.dir/"recovered-db",test.dir/"recovered-secret"};
  bool restored=false;
  try { LocalSecretStore::restore(recovered,out,key);restored=true; }
  catch(const Error&) {}
  if(restored) { valid_snapshot(recovered);usable_login(recovered,"Alice"); }
  else check(!fs::exists(recovered.db)&&!fs::exists(recovered.secrets),
             "partial backup created a restore destination");
  if(fs::exists(key)) {
    const auto before_key=read_file(key);
    const auto before_out=fs::exists(out)?read_file(out):Bytes{};
    LocalSecretStore store(test.store);AuthService auth(store);
    rejects([&]{auth.backup(out,key);},"retry overwrote an existing partial export");
    check(read_file(key)==before_key,"retry replaced recovery key");
    if(fs::exists(out))check(read_file(out)==before_out,"retry replaced partial backup");
  }
  usable_login(test.store,"Alice");
}
} // namespace

extern "C" int __real_fsync(int);
extern "C" ssize_t __real_write(int,const void*,size_t);
extern "C" int __real_renameat(int,const char*,int,const char*);
extern "C" int __wrap_fsync(int fd) {
  if(intercept(Io::sync))return -1;
  return __real_fsync(fd);
}
extern "C" ssize_t __wrap_write(int fd,const void* data,size_t size) {
  if(injection.armed&&injection.remainder) {
    injection.remainder=false;errno=EIO;return -1;
  }
  if(intercept(Io::write)) {
    if(injection.mode==Mode::partial&&size>1) {
      injection.remainder=true;
      return __real_write(fd,data,size/2);
    }
    return -1;
  }
  return __real_write(fd,data,size);
}
extern "C" int __wrap_renameat(int from,const char* source,int to,const char* target) {
  if(intercept(Io::rename))return -1;
  return __real_renameat(from,source,to,target);
}

int main() {
  try {
    Temp temp;
    const auto start=std::chrono::steady_clock::now();
    const auto fixture=paths(temp.path/"fixture");
    fs::create_directory(temp.path/"fixture");
    LocalSecretStore::initialize(fixture);
    LocalSecretStore store(fixture);AuthService auth(store);
    auth.register_user("Alice",bytes("artificial-test-password"),Digest{});
    {
      // Storage-only fixture: exercises multiple restore records without
      // spending an Argon2 invocation on an account that is never logged in.
      auto transaction=store.transaction();
      UserState fixture_state;fixture_state.version=1;fixture_state.seed=random_key();
      transaction->commit("StorageFixture",fixture_state);
    }
    const auto archive=temp.path/"fixture-backup",key=temp.path/"fixture-key";
    auth.backup(archive,key);
    std::size_t cases=0;
    for(auto operation:{Operation::initialize,Operation::registration,Operation::backup,Operation::restore}) {
      auto baseline=prepare(temp.path/(std::string(name(operation))+"-baseline"),operation,fixture,archive,key);
      injection={};injection.armed=true;
      try { perform(baseline); } catch(...) { injection.armed=false;throw; }
      injection.armed=false;
      const auto counts=injection.calls;
      check(counts[0]>0&&counts[1]>0,"operation did not reach real durability I/O");
      std::cout<<name(operation)<<": fsync="<<counts[0]<<" write="<<counts[1]<<" renameat="<<counts[2]<<'\n';
      for(auto io:{Io::sync,Io::write,Io::rename}) {
        for(int point=1;point<=counts[static_cast<unsigned>(io)];++point) {
          for(auto mode:{Mode::fail,Mode::crash,Mode::partial}) {
            if(mode==Mode::partial&&io!=Io::write)continue;
            check(std::chrono::steady_clock::now()-start<std::chrono::seconds(90),"fault matrix exceeded time budget");
            const auto label=std::string(name(operation))+"-"+std::to_string(cases++);
            auto test=prepare(temp.path/label,operation,fixture,archive,key);
            std::cout.flush();
            const auto child=fork();
            check(child>=0,"fork failed");
            if(child==0) {
              injection={};injection.armed=true;injection.selected=io;injection.mode=mode;injection.point=point;
              try { perform(test);_exit(90); }
              catch(const CommitUnclear&) { _exit(injection.fired?3:91); }
              catch(const Error&) { _exit(injection.fired?1:92); }
              catch(...) { _exit(93); }
            }
            const auto exit=wait_child(child);
            const bool unclear=io==Io::sync&&point==counts[0]&&operation!=Operation::backup;
            check(exit==(mode==Mode::crash?77:unclear?3:1),label+": wrong exception or injection missed (exit "+std::to_string(exit)+")");
            try { verify(test,io,point,counts[0],mode==Mode::partial); }
            catch(const std::exception& e) { throw Error(label+": "+e.what()); }
          }
        }
      }
    }
    // An unrelated 32-byte key must never authenticate the archive or create roots.
    const auto wrong_key=temp.path/"wrong-key";
    fs::copy_file(key,wrong_key);
    {
      auto value=read_file(wrong_key);value[0]^=1;
      std::ofstream output(wrong_key,std::ios::binary|std::ios::trunc);
      output.write(reinterpret_cast<const char*>(value.data()),value.size());
      check(bool(output),"cannot write wrong-key fixture");
    }
    const auto wrong=paths(temp.path/"wrong-restore");
    rejects([&]{LocalSecretStore::restore(wrong,archive,wrong_key);},"wrong recovery key accepted");
    check(!fs::exists(wrong.db)&&!fs::exists(wrong.secrets),"wrong key created restore roots");
    usable_login(fixture,"Alice");
    std::cout<<"lifecycle faults: "<<cases<<" crash/error/partial-write boundaries passed\n";
    return 0;
  } catch(const std::exception& e) {
    injection.armed=false;
    std::cerr<<"lifecycle faults: "<<e.what()<<'\n';
    return 1;
  }
}
