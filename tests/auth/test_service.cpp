#include "bruce/auth/auth.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace bruce::auth;
void check(bool v){
  if(!v)throw Error("check failed");
}
template<class F> void rejects(F f){
  bool failed=false;
  try{
    f();
  }
  catch(const Error&){
    failed=true;
  }
  check(failed);
}
std::string snapshot(const std::filesystem::path&p){
  std::string out;
  for(auto&e:std::filesystem::directory_iterator(p))if(e.path().filename()!=".lock"){
    std::ifstream f(e.path(),std::ios::binary);
    out+=e.path().filename().string();
    out+=std::string(std::istreambuf_iterator<char>(f),{});
  }
  return out;
}
int main(){
  char temp[]="/tmp/bruce-service-XXXXXX";
  auto dir=mkdtemp(temp);
  if(!dir)return 1;
  std::filesystem::path base(dir);
  try{
    Paths paths{
      base/"db",base/"secret"
    };
    LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);
    AuthService auth(store);
    Digest factor{};
    auto password=bytes("password");
    check(auth.register_user("Alice",password,factor).version==1);
    rejects([&]{
      auth.register_user("Alice",password,factor);
    });
    auto before=snapshot(paths.db)+snapshot(paths.secrets);
    check(auth.authenticate_and_advance("Alice",bytes("wrong"),factor)==LoginResult::rejected);
    Digest other{};
    other[0]=1;
    check(auth.authenticate_and_advance("Alice",password,other)==LoginResult::rejected);
    check(before==snapshot(paths.db)+snapshot(paths.secrets));
    check(auth.authenticate_and_advance("Alice",password,factor)==LoginResult::advanced);
    check(auth.status("Alice").version==2);
    // Failed/uncommitted public writes must not poison a consistent recovery snapshot.
    {
      std::ofstream orphan(paths.db/("r-"+std::string(64,'a')));
      orphan<<"truncated orphan";
    }
    chmod((paths.db/("r-"+std::string(64,'a'))).c_str(),0600);
    auth.backup(base/"backup",base/"recovery");
    check((std::filesystem::status(base/"recovery").permissions()&std::filesystem::perms::others_all)==std::filesystem::perms::none);
    rejects([&]{
      auth.backup(paths.db/"bad",base/"bad-key");
    });
    Paths restored{
      base/"restored-db",base/"restored-secret"
    };
    LocalSecretStore::restore(restored,base/"backup",base/"recovery");
    LocalSecretStore rst(restored);
    AuthService a2(rst);
    check(a2.status("Alice").version==2);
    check(a2.authenticate_and_advance("Alice",password,factor)==LoginResult::advanced);
    rejects([&]{
      LocalSecretStore::restore(restored,base/"backup",base/"recovery");
    });
    {
      std::fstream f(base/"backup",std::ios::binary|std::ios::in|std::ios::out);
      f.seekp(35);
      f.put('x');
    }
    rejects([&]{
      LocalSecretStore::restore({
        base/"bad-db",base/"bad-secret"
      },base/"backup",base/"recovery");
    });
    check(!std::filesystem::exists(base/"bad-secret"));
    // A restrictive caller umask must not make a valid login unable to
    // create its next protected public record.
    Paths masked{base/"masked-db",base/"masked-secret"};
    LocalSecretStore::initialize(masked);
    LocalSecretStore masked_store(masked);
    AuthService masked_auth(masked_store);
    masked_auth.register_user("Synthetic",password,factor);
    struct Mask {
      mode_t old;
      explicit Mask(mode_t value):old(umask(value)){}
      ~Mask(){umask(old);}
    } mask(0277);
    check(masked_auth.authenticate_and_advance("Synthetic",password,factor)==LoginResult::advanced);
    check(masked_auth.status("Synthetic").version==2);
    masked_auth.backup(base/"masked-backup",base/"masked-key");
    Paths masked_restore{base/"masked-restore-db",base/"masked-restore-secret"};
    LocalSecretStore::restore(masked_restore,base/"masked-backup",base/"masked-key");
    LocalSecretStore verified_restore(masked_restore);
    AuthService restored_auth(verified_restore);
    check(restored_auth.status("Synthetic").version==2);
    // A missing historical predecessor must stop export before a recovery key
    // is published, while the still-valid active credential remains usable.
    Paths history{base/"history-db",base/"history-secret"};
    LocalSecretStore::initialize(history);
    LocalSecretStore history_store(history);
    AuthService history_auth(history_store);
    history_auth.register_user("SyntheticHistory",password,factor);
    std::filesystem::path first_record;
    for(const auto& entry:std::filesystem::directory_iterator(history.db))
      if(entry.path().filename().string().starts_with("r-"))first_record=entry.path();
    check(!first_record.empty());
    check(history_auth.authenticate_and_advance("SyntheticHistory",password,factor)==LoginResult::advanced);
    std::filesystem::remove(first_record);
    check(history_auth.status("SyntheticHistory").version==2);
    rejects([&]{history_auth.backup(base/"broken-history-backup",base/"broken-history-key");});
    check(!std::filesystem::exists(base/"broken-history-key"));
    check(!std::filesystem::exists(base/"broken-history-backup"));
    check(history_auth.authenticate_and_advance("SyntheticHistory",password,factor)==LoginResult::advanced);
    std::cout<<"service: authentication, recovery, umask and broken-history checks passed\n";
  }
  catch(const std::exception&e){
    std::cerr<<e.what()<<'\n';
    std::filesystem::remove_all(base);
    return 1;
  }
  std::filesystem::remove_all(base);
}
