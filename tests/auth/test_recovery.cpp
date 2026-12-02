#include "bruce/auth/auth.hpp"
#include "codec.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace bruce::auth;
using namespace bruce::auth::detail;
void check(bool v){
  if(!v)throw Error("recovery assertion failed");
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
void write_file(const std::filesystem::path&p,const Bytes&b){
  std::ofstream f(p,std::ios::binary);
  f.write(reinterpret_cast<const char*>(b.data()),b.size());
  f.close();
  chmod(p.c_str(),0600);
}
int main(){
  char temp[]="/tmp/bruce-recovery-XXXXXX";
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
    auth.register_user("Alice",password,factor);
    auth.authenticate_and_advance("Alice",password,factor);
    Bytes snapshot;
    {
      auto t=store.transaction();
      snapshot=t->snapshot();
    }
    struct Entry{
      std::uint32_t kind;
      std::string name;
      Bytes data;
    };
    std::vector<Entry> entries;
    Reader r{snapshot};
    r.magic("BRSNAP01");
    auto count=r.u32();
    for(std::uint32_t i=0;i<count;++i){
      auto kind=r.u32();
      auto name=r.text(66);
      auto data=r.blob(4096);
      if(kind==0&&name.starts_with("r-")){
        Reader p{data};
        p.raw(8);
        p.text();
        if(p.u64()==1)continue;
      }
      entries.push_back({
        kind,name,data
      });
    }
    r.end();
    Writer malformed;
    malformed.raw(bytes("BRSNAP01"));
    malformed.u32(entries.size());
    for(auto&e:entries){
      malformed.u32(e.kind);
      malformed.text(e.name);
      malformed.blob(e.data);
    }
    auto key=random_key();
    write_file(base/"key",Bytes(key.value.begin(),key.value.end()));
    auto encrypted=seal(key,malformed.data);
    Bytes archive=bytes("BRBACK01");
    archive.insert(archive.end(),encrypted.begin(),encrypted.end());
    write_file(base/"archive",archive);
    Paths restored{
      base/"out-db",base/"out-secret"
    };
    rejects([&]{
      LocalSecretStore::restore(restored,base/"archive",base/"key");
    });
    check(!std::filesystem::exists(restored.secrets));
    // Authenticated but malformed payloads must fail before destination creation.
    std::vector<Bytes> malformed_payloads;
    {auto b=snapshot;b.push_back(0);malformed_payloads.push_back(std::move(b));}
    {auto b=snapshot;b.resize(8);malformed_payloads.push_back(std::move(b));}
    {auto b=snapshot;b[8]=255;malformed_payloads.push_back(std::move(b));}
    {auto b=snapshot;b[15]=2;malformed_payloads.push_back(std::move(b));}
    {auto b=snapshot;b[16]=255;malformed_payloads.push_back(std::move(b));}
    {auto b=snapshot;b[0]='X';malformed_payloads.push_back(std::move(b));}
    {Reader first{snapshot};first.magic("BRSNAP01");first.u32();first.u32();first.text(66);first.blob(4096);
     auto b=snapshot;Writer n;n.u32(count+1);std::copy(n.data.begin(),n.data.end(),b.begin()+8);b.insert(b.end(),snapshot.begin()+12,snapshot.begin()+first.pos);malformed_payloads.push_back(std::move(b));}
    for(std::size_t i=0;i<malformed_payloads.size();++i){
      auto cipher=seal(key,malformed_payloads[i]);auto framed=frame_backup(cipher);auto path=base/("malformed-"+std::to_string(i));write_file(path,framed);
      Paths dest{base/("invalid-db-"+std::to_string(i)),base/("invalid-secret-"+std::to_string(i))};
      rejects([&]{LocalSecretStore::restore(dest,path,base/"key");});check(!std::filesystem::exists(dest.secrets));
    }
    Paths many{
      base/"many-db",base/"many-secret"
    };
    LocalSecretStore::initialize(many);
    LocalSecretStore many_store(many);
    {
      auto t=many_store.transaction();
      for(int i=0;i<256;++i){
        UserState state;
        state.version=1;
        state.seed=random_key();
        t->commit("user"+std::to_string(i),state);
      }
    }
    AuthService many_auth(many_store);
    many_auth.backup(base/"many-backup",base/"many-key");
    Paths recovered{
      base/"many-out-db",base/"many-out-secret"
    };
    LocalSecretStore::restore(recovered,base/"many-backup",base/"many-key");
    LocalSecretStore recovered_store(recovered);
    AuthService recovered_auth(recovered_store);
    for(int i=0;i<256;++i)check(recovered_auth.status("user"+std::to_string(i)).version==1);
    std::cout<<"recovery: authenticated snapshot with missing predecessor rejected before destination writes\n";
  }
  catch(const std::exception&e){
    std::cerr<<e.what()<<'\n';
    std::filesystem::remove_all(base);
    return 1;
  }
  std::filesystem::remove_all(base);
}
