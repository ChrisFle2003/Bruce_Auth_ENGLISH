// Bounded, reproducible GCC trace-pc guided campaigns; not LLVM libFuzzer.
#include "bruce/auth/auth.hpp"
#include "codec.hpp"
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace bruce::auth;
using namespace bruce::auth::detail;
extern "C" void bruce_fuzz_begin();
extern "C" std::size_t bruce_fuzz_end();
extern "C" std::size_t bruce_fuzz_coverage();
namespace {
struct Temp {
  std::filesystem::path path;
  Temp() { char p[]="/tmp/bruce-fuzz-XXXXXX"; auto* q=mkdtemp(p); if(!q)throw Error("mkdtemp failed");path=q; }
  ~Temp(){std::error_code e;std::filesystem::remove_all(path,e);}
};
void check(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
void write_file(const std::filesystem::path& path,std::span<const Byte> data){
  std::ofstream out(path,std::ios::binary|std::ios::trunc);
  if(!out)throw Error("fuzz fixture open failed");
  out.write(reinterpret_cast<const char*>(data.data()),data.size());out.close();
  if(!out||chmod(path.c_str(),0600))throw Error("fuzz fixture write failed");
}
struct Entry {std::uint32_t kind;std::string name;Bytes data;};
struct Fixture {
  Key root,seed,key;Digest id{};std::vector<Entry> entries;
  Fixture(){
    for(std::size_t i=0;i<32;++i){root.value[i]=Byte(i);seed.value[i]=Byte(i+32);key.value[i]=Byte(i+64);id[i]=Byte(i+96);}
    Writer pair;pair.raw(bytes("BRPAIR01"));pair.raw(id);
    Writer secret;secret.raw(bytes("BRROOT01"));secret.raw(id);secret.raw(root.value);
    Writer pub;pub.raw(bytes("BRPUB001"));pub.text("FuzzUser");pub.u64(1);pub.u32(1);pub.u32(65536);pub.u32(3);pub.u32(1);Salt salt{};Digest factor{},zero{};
    pub.raw(salt);pub.raw(verifier(root,seed,"FuzzUser",bytes("synthetic-fuzz-password"),factor,1,salt));pub.raw(zero);pub.raw(zero);
    auto ph=hash(pub.data);auto chain_data=domain("chain");chain_data.raw(zero);chain_data.raw(ph);
    Writer active;active.raw(bytes("BRACTV01"));active.raw(id);active.text("FuzzUser");active.u64(1);active.raw(seed.value);active.raw(ph);active.raw(hash(chain_data.data));active.raw(mac(derive(root,"integrity"),active.data));
    // Public entry deliberately precedes active entry, to exercise parse_record.
    entries={{0,".pair",pair.data},{1,".root",secret.data},{0,"r-"+hex(ph),pub.data},{1,"u-"+hex(hash(bytes("FuzzUser"))),active.data}};
  }
  Bytes snapshot(const std::vector<Entry>& source)const{
    Writer w;w.raw(bytes("BRSNAP01"));w.u32(static_cast<std::uint32_t>(source.size()));
    for(auto&e:source){w.u32(e.kind);w.text(e.name);w.blob(e.data);}return w.data;
  }
  Bytes snapshot()const{return snapshot(entries);}
  Bytes records(std::span<const Byte> input)const{
    if(input.empty())return {};
    auto changed=entries;const auto choice=input[0]%4;auto& e=changed[choice];e.data.assign(input.begin()+1,input.end());
    if(choice==2)e.name="r-"+hex(hash(e.data));
    if(choice==3&&e.data.size()>=32){
      auto body=std::span<const Byte>(e.data).first(e.data.size()-32);auto tag=mac(derive(root,"integrity"),body);
      std::copy(tag.begin(),tag.end(),e.data.end()-32);
    }
    return snapshot(changed);
  }
};
struct Rng {
  std::uint64_t x;
  std::uint64_t next(){x^=x<<13;x^=x>>7;x^=x<<17;return x;}
};
Bytes mutate(const Bytes& original,Rng& rng){
  Bytes b=original;auto op=rng.next()%7;
  if(b.empty()){b.push_back(Byte(rng.next()));return b;}
  const auto i=std::size_t(rng.next()%b.size());
  switch(op){
    case 0:b[i]^=Byte(1u<<(rng.next()%8));break;
    case 1:b[i]=Byte(rng.next());break;
    case 2:b.resize(i);break;
    case 3:if(b.size()<8192)b.insert(b.begin()+i,Byte(rng.next()));break;
    case 4:for(std::size_t j=i;j<std::min(i+8,b.size());++j)b[j]=0xff;break;
    case 5:if(b.size()<8192)b.push_back(0);break;
    case 6:for(std::size_t j=i;j<std::min(i+4,b.size());++j)b[j]=0;break;
  }
  return b;
}
void codec(std::span<const Byte> input){
  Reader r{input};auto op=r.u32()%6;
  switch(op){
    case 0:r.text(64);break;
    case 1:r.blob(4096);break;
    case 2:r.u32();r.u64();r.array<32>();break;
    case 3:r.magic("BRSNAP01");r.u32();r.text(66);r.blob(4096);break;
    case 4:r.raw(r.u64());break;
    case 5:{auto b=r.raw(input.size()-r.pos);Writer w;w.blob(b);Reader back{w.data};check(equal(back.blob(8192),b),"codec roundtrip changed bytes");back.end();break;}
  }
  r.end();
}
std::uint64_t number(std::string_view s){std::uint64_t v=0;auto r=std::from_chars(s.data(),s.data()+s.size(),v);if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size())throw Error("invalid numeric argument");return v;}
}
int main(int argc,char**argv){
  try{
    if(argc!=4)throw Error("usage: fuzz_auth codec|envelope|snapshot|records ITERATIONS SEED");
    std::string mode=argv[1];check(mode=="codec"||mode=="envelope"||mode=="snapshot"||mode=="records","invalid fuzz mode");
    auto runs=number(argv[2]),seed=number(argv[3]);check(runs>0&&runs<=100000&&seed>0,"fuzz budget/seed out of range");
    initialize_crypto();Temp temp;Fixture fixture;Rng rng{seed};auto plain=fixture.snapshot();std::vector<Bytes> corpus;
    if(mode=="codec"){
      for(std::uint32_t i=0;i<6;++i){Writer w;w.u32(i);if(i==0)w.text("FuzzUser");if(i==1||i==5)w.blob(bytes("test"));if(i==2){w.u32(1);w.u64(1);w.raw(fixture.id);}if(i==3){w.raw(bytes("BRSNAP01"));w.u32(1);w.text(".root");w.blob(bytes("test"));}if(i==4)w.u64(0);corpus.push_back(w.data);}
    }else if(mode=="records"){
      for(Byte i=0;i<4;++i){Bytes b{i};b.insert(b.end(),fixture.entries[i].data.begin(),fixture.entries[i].data.end());corpus.push_back(std::move(b));}
    }else if(mode=="snapshot")corpus.push_back(plain);
    else corpus.push_back(frame_backup(seal(fixture.key,plain)));
    write_file(temp.path/"key",fixture.key.value);
    std::size_t accepted=0,rejected=0,guided=0;
    for(std::uint64_t iteration=0;iteration<runs;++iteration){
      // Regular unmutated controls prevent campaigns from only exploring rejection paths.
      Bytes input=iteration%32==0?corpus.front():mutate(corpus[rng.next()%corpus.size()],rng);
      bool ok=false,controlled=false;
      bruce_fuzz_begin();
      try{
        if(mode=="codec")codec(input);
        else{
          Bytes envelope=mode=="envelope"?input:frame_backup(seal(fixture.key,mode=="records"?fixture.records(input):input));
          write_file(temp.path/"input",envelope);
          Paths dest{temp.path/"db",temp.path/"secret"};
          LocalSecretStore::restore(dest,temp.path/"input",temp.path/"key");
          // Every accepted snapshot must be an operational store and re-backupable.
          LocalSecretStore store(dest);auto t=store.transaction();auto roundtrip=t->snapshot();check(!roundtrip.empty(),"accepted snapshot unusable");
        }
        ok=true;
      }catch(const Error&){controlled=true;}
      auto novelty=bruce_fuzz_end();
      if(iteration%32==0)check(ok,"valid fuzz control rejected");
      if(ok)++accepted;else if(controlled)++rejected;
      if(novelty&&corpus.size()<256){corpus.push_back(input);++guided;}
      if(mode!="codec"){
        // Rejected input must never expose an active partial restore. A valid store
        // that is active but cannot snapshot is a separate invariant failure.
        if(!ok&&std::filesystem::exists(temp.path/"secret/.ready")){
          LocalSecretStore store({temp.path/"db",temp.path/"secret"});auto t=store.transaction();t->snapshot();
        }
        std::filesystem::remove_all(temp.path/"db");std::filesystem::remove_all(temp.path/"secret");
      }
    }
    check(accepted+rejected==runs,"fuzz case accounting mismatch");check(bruce_fuzz_coverage()>0,"coverage instrumentation inactive");
    std::cout<<"{\"mode\":\""<<mode<<"\",\"seed\":"<<seed<<",\"runs\":"<<runs<<",\"accepted\":"<<accepted<<",\"controlled_rejections\":"<<rejected<<",\"pc_bitmap_slots\":"<<bruce_fuzz_coverage()<<",\"corpus_entries\":"<<corpus.size()<<",\"novel_inputs\":"<<guided<<"}\n";
  }catch(const std::exception&e){bruce_fuzz_end();std::cerr<<"fuzz campaign failed: "<<e.what()<<'\n';return 1;}
}
