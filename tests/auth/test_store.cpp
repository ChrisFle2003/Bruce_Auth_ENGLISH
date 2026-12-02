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
int main(){
  char temp[]="/tmp/bruce-store-XXXXXX";
  auto dir=mkdtemp(temp);
  if(!dir)return 1;
  std::filesystem::path base(dir);
  try{
    Paths paths{
      base/"db",base/"secret"
    };
    LocalSecretStore::initialize(paths);
    LocalSecretStore store(paths);
    {
      auto t=store.transaction();
      check(!t->load_user("Alice"));
      UserState s;
      s.version=1;
      s.seed=random_key();
      s.salt=random_salt();
      t->commit("Alice",s);
    }
    {
      auto t=store.transaction();
      check(t->load_user("Alice")->version==1);
      rejects([&]{
        UserState bad;bad.version=1;t->commit("Alice",bad);
      });
    }
    rejects([&]{
      LocalSecretStore::initialize(paths);
    });
    chmod(paths.secrets.c_str(),0755);
    rejects([&]{
      store.transaction();
    });
    chmod(paths.secrets.c_str(),0700);
    std::filesystem::create_directory_symlink(paths.secrets,base/"link");
    rejects([&]{
      LocalSecretStore bad({
        paths.db,base/"link"
      });bad.transaction();
    });
    Paths other{
      base/"db2",base/"secret2"
    };
    LocalSecretStore::initialize(other);
    rejects([&]{
      LocalSecretStore bad({
        paths.db,other.secrets
      });bad.transaction();
    });
    std::cout<<"store: 7 checks passed\n";
  }
  catch(const std::exception&e){
    std::cerr<<e.what()<<'\n';
    std::filesystem::remove_all(base);
    return 1;
  }
  std::filesystem::remove_all(base);
}
