#include "bruce/auth/auth.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <signal.h>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using namespace bruce::auth;
namespace fs = std::filesystem;
namespace {
constexpr int workers=4,rounds=2;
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
    char name[]="/tmp/bruce-concurrency-XXXXXX";
    const auto p=mkdtemp(name);
    check(p!=nullptr,"mkdtemp failed");path=p;
  }
  ~Temp() { std::error_code ec;fs::remove_all(path,ec); }
};
struct Threads {
  std::atomic<bool> start{false};
  std::vector<std::thread> threads;
  void join() {
    start.store(true,std::memory_order_release);
    for(auto& thread:threads)if(thread.joinable())thread.join();
  }
  ~Threads() { join(); }
};
struct Children {
  std::vector<pid_t> pids;
  ~Children() {
    for(auto pid:pids)if(pid>0)kill(pid,SIGKILL);
    for(auto pid:pids)if(pid>0) {
      int status;
      while(waitpid(pid,&status,0)<0&&errno==EINTR) {}
    }
  }
  int wait(std::size_t index) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(40);
    int status=0;
    for(;;) {
      const auto result=waitpid(pids[index],&status,WNOHANG);
      if(result==pids[index]) {
        pids[index]=-1;
        check(WIFEXITED(status),"concurrency child died from a signal");
        return WEXITSTATUS(status);
      }
      if(result<0&&errno!=EINTR)throw Error("waitpid failed");
      check(std::chrono::steady_clock::now()<deadline,"concurrent processes timed out (possible deadlock)");
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
};
struct Pipe {
  int read=-1,write=-1;
  Pipe() {
    int fds[2];check(pipe(fds)==0,"pipe failed");read=fds[0];write=fds[1];
  }
  ~Pipe() { if(read>=0)close(read);if(write>=0)close(write); }
};
std::string registered_name(const std::string& phase,int worker,int round) {
  return phase+"User"+std::to_string(worker)+"Round"+std::to_string(round);
}
// Every worker owns its own store/service objects, shares one artificial login,
// registers distinct accounts, and exports/restores snapshots while peers write.
bool run_worker(const Paths& paths,const fs::path& base,const std::string& phase,
                int worker,std::uint64_t min_version,std::uint64_t max_version) {
  LocalSecretStore store(paths);AuthService auth(store);
  const auto password=bytes("artificial-concurrency-password");
  const Digest factor{};
  bool won=false;
  try { auth.register_user(phase+"Contended",password,factor);won=true; }
  catch(const Error& error) {
    if(std::string_view(error.what())!="user already exists")throw;
  }
  for(int round=0;round<rounds;++round) {
    check(auth.authenticate_and_advance("Alice",password,factor)==LoginResult::advanced,
          "concurrent valid login rejected");
    const auto user=registered_name(phase,worker,round);
    check(auth.register_user(user,password,factor).version==1,"concurrent registration returned wrong version");
    const auto tag=phase+"-"+std::to_string(worker)+"-"+std::to_string(round);
    const auto backup=base/(tag+"-backup"),key=base/(tag+"-key");
    auth.backup(backup,key);
    const Paths recovered{base/(tag+"-db"),base/(tag+"-secret")};
    LocalSecretStore::restore(recovered,backup,key);
    LocalSecretStore recovered_store(recovered);AuthService recovered_auth(recovered_store);
    const auto version=recovered_auth.status("Alice").version;
    check(version>=min_version&&version<=max_version,"snapshot observed an impossible login version");
    check(recovered_auth.status(user).version==1,"snapshot lost the worker's completed registration");
    check(recovered_auth.status(phase+"Contended").version==1,"contended registration was partially active");
    {
      // snapshot() traverses every predecessor, checking the restored history.
      auto transaction=recovered_store.transaction();
      check(!transaction->snapshot().empty(),"concurrent backup has inconsistent history");
    }
  }
  return won;
}
void verify_phase(const Paths& paths,const std::string& phase,std::uint64_t version) {
  LocalSecretStore store(paths);AuthService auth(store);
  check(auth.status("Alice").version==version,"lost or duplicate shared-user login advancement");
  check(auth.status(phase+"Contended").version==1,"contended registration did not commit exactly once");
  for(int worker=0;worker<workers;++worker)for(int round=0;round<rounds;++round)
    check(auth.status(registered_name(phase,worker,round)).version==1,"missing or duplicate registered user");
  auto transaction=store.transaction();
  check(!transaction->snapshot().empty(),"final concurrent history is inconsistent");
}
} // namespace

int main() {
  try {
    Temp temp;
    const Paths paths{temp.path/"db",temp.path/"secret"};
    LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);AuthService auth(store);
    const auto password=bytes("artificial-concurrency-password");
    const Digest factor{};
    auth.register_user("Alice",password,factor);
    const std::uint64_t thread_version=1+workers*rounds;
    std::array<std::string,workers> errors;
    std::array<bool,workers> winners{};
    {
      Threads group;
      for(int worker=0;worker<workers;++worker) {
        group.threads.emplace_back([&,worker] {
          while(!group.start.load(std::memory_order_acquire))std::this_thread::yield();
          try { winners[worker]=run_worker(paths,temp.path,"Thread",worker,1,thread_version); }
          catch(const std::exception& e) { errors[worker]=e.what(); }
          catch(...) { errors[worker]="unexpected exception"; }
        });
      }
      group.join();
    }
    int thread_winners=0;
    for(int worker=0;worker<workers;++worker) {
      check(errors[worker].empty(),"thread "+std::to_string(worker)+": "+errors[worker]);
      thread_winners+=winners[worker];
    }
    check(thread_winners==1,"simultaneous threaded registration did not have exactly one winner");
    verify_phase(paths,"Thread",thread_version);

    // Fork only after all threads have joined and no transaction is held.
    // Each child constructs fresh store/service instances after the start gate.
    const std::uint64_t process_version=thread_version+workers*rounds;
    Pipe gate;
    Children children;
    std::cout.flush();std::cerr.flush();
    for(int worker=0;worker<workers;++worker) {
      const auto child=fork();check(child>=0,"fork failed");
      if(child==0) {
        close(gate.write);
        char token;
        ssize_t size;
        do { size=read(gate.read,&token,1); } while(size<0&&errno==EINTR);
        close(gate.read);
        if(size!=1)_exit(101);
        try { _exit(run_worker(paths,temp.path,"Process",worker,thread_version,process_version)?10:0); }
        catch(const std::exception& e) { std::cerr<<"process "<<worker<<": "<<e.what()<<'\n';_exit(100); }
        catch(...) { _exit(102); }
      }
      children.pids.push_back(child);
    }
    close(gate.read);gate.read=-1;
    for(int worker=0;worker<workers;++worker) {
      const char token='x';
      ssize_t size;
      do { size=write(gate.write,&token,1); } while(size<0&&errno==EINTR);
      check(size==1,"process start gate failed");
    }
    close(gate.write);gate.write=-1;
    int process_winners=0;
    for(std::size_t worker=0;worker<children.pids.size();++worker) {
      const auto result=children.wait(worker);
      check(result==0||result==10,"concurrent process failed with exit "+std::to_string(result));
      process_winners+=result==10;
    }
    check(process_winners==1,"simultaneous process registration did not have exactly one winner");
    verify_phase(paths,"Process",process_version);
    verify_phase(paths,"Thread",process_version);
    check(auth.authenticate_and_advance("Alice",bytes("wrong-password"),factor)==LoginResult::rejected,
          "wrong password authenticated after concurrent work");
    Digest wrong_factor{};wrong_factor[0]=1;
    check(auth.authenticate_and_advance("Alice",password,wrong_factor)==LoginResult::rejected,
          "wrong factor authenticated after concurrent work");
    check(auth.status("Alice").version==process_version,"rejected login advanced the final version");
    rejects([&]{auth.register_user("Alice",password,factor);},"duplicate registration overwrote Alice");

    // Check an exported credential against its original factor and password.
    const auto saved=temp.path/"Process-0-1";
    LocalSecretStore recovered({fs::path(saved.string()+"-db"),fs::path(saved.string()+"-secret")});
    AuthService recovered_auth(recovered);
    const auto before=recovered_auth.status("Alice").version;
    check(recovered_auth.authenticate_and_advance("Alice",password,factor)==LoginResult::advanced,
          "concurrent snapshot credential cannot authenticate");
    check(recovered_auth.status("Alice").version==before+1,"restored login advanced by an incorrect amount");
    check(auth.authenticate_and_advance("Alice",password,factor)==LoginResult::advanced,
          "live credential cannot authenticate after concurrent backups");
    check(auth.status("Alice").version==process_version+1,"final live login advanced by an incorrect amount");
    std::cout<<"concurrency: 4 threads + 4 processes, 16 logins, 18 registrations, 16 backup/restores; exact versions passed\n";
    return 0;
  } catch(const std::exception& e) {
    std::cerr<<"concurrency: "<<e.what()<<'\n';
    return 1;
  }
}
