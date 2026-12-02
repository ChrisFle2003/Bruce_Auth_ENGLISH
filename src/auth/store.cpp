#include "bruce/auth/auth.hpp"
#include "files.hpp"
#include <limits>
#include <set>
#include <map>
#include <sys/inotify.h>
namespace bruce::auth {
  using namespace detail;
  namespace {
    constexpr std::string_view pair_magic="BRPAIR01",root_magic="BRROOT01",active_magic="BRACTV01",public_magic="BRPUB001";
    std::string account(std::string_view user){
      return "u-"+hex(hash(bytes(user)));
    }
    struct Record {
      std::string user;
      std::uint64_t version;
      Salt salt;
      Digest verifier,previous,previous_chain;
    };
    Record parse_record(std::span<const Byte> data){
      Reader r{data};
      r.magic(public_magic);
      Record p;
      p.user=r.text();
      validate_user(p.user);
      p.version=r.u64();
      require(p.version>0,"invalid version");
      require(r.u32()==1&&r.u32()==65536&&r.u32()==3&&r.u32()==1,"unsupported pipeline or KDF parameters");
      p.salt=r.array<16>();
      p.verifier=r.array<32>();
      p.previous=r.array<32>();
      p.previous_chain=r.array<32>();
      r.end();
      return p;
    }
    Digest chain(const Digest& previous,const Digest& record){
      auto w=domain("chain");
      w.raw(previous);
      w.raw(record);
      return hash(w.data);
    }
    class FileComputePermit final:public ComputePermit {
      Fd fd_;
      public: explicit FileComputePermit(Fd fd):fd_(std::move(fd)){}
    };
    Fd compute_slot(int dir,std::string_view name){
      // The caller holds the store lock. Publish only a fully protected file:
      // a crash before rename leaves an ignorable .tmp-* orphan, not a bad slot.
      if(!exists_at(dir,name)){
        auto tmp=".tmp-kdf-"+hex(random_salt());
        try{
          write_new(dir,tmp,std::span<const Byte>{});
          require(renameat(dir,tmp.c_str(),dir,std::string(name).c_str())==0,"cannot publish computation slot");
        }catch(...){unlinkat(dir,tmp.c_str(),0);throw;}
      }
      return open_legacy_lock(dir,name);
    }
    class Transaction final:public StoreTransaction {
      Fd db_,secret_;
      Lock lock_;
      Key root_;
      Digest id_{};
      bool uncertain_=false;
      void ready(){
        require(!uncertain_,"reopen store after unclear commit");
        lock_.reacquire();
      }
      public: Transaction(Fd db,Fd secret):db_(std::move(db)),secret_(std::move(secret)),lock_(secret_.n){
        auto root=read_at(secret_.n,".root",128);
        Reader r{root};
        r.magic(root_magic);
        id_=r.array<32>();
        root_.value=r.array<32>();
        r.end();
        auto pair=read_at(db_.n,".pair",64);
        Reader p{pair};
        p.magic(pair_magic);
        require(equal(p.raw(32),id_),"store roots do not belong together");
        p.end();
        require(equal(read_at(db_.n,".ready",32),id_)&&equal(read_at(secret_.n,".ready",32),id_),"store initialization or restore is incomplete");
      }
      const Key& root_key()const override{
        return root_;
      }
      std::unique_ptr<ComputePermit> pause_for_compute()override{
        ready();
        auto first=compute_slot(secret_.n,".kdf-0");
        auto second=compute_slot(secret_.n,".kdf-1");
        lock_.release();
        if(flock(first.n,LOCK_EX|LOCK_NB)==0)return std::make_unique<FileComputePermit>(std::move(first));
        require(errno==EWOULDBLOCK,"computation slot locking failed");
        if(flock(second.n,LOCK_EX|LOCK_NB)==0)return std::make_unique<FileComputePermit>(std::move(second));
        require(errno==EWOULDBLOCK,"computation slot locking failed");
        while(flock(first.n,LOCK_EX)!=0)if(errno!=EINTR)throw Error("computation slot locking failed");
        return std::make_unique<FileComputePermit>(std::move(first));
      }
      std::optional<UserState> read_user(std::string_view user){
        validate_user(user);
        auto name=account(user);
        if(!exists_at(secret_.n,name))return {};
        auto data=read_at(secret_.n,name,512);
        require(data.size()>=32,"truncated active record");
        auto body=std::span<const Byte>(data).first(data.size()-32);
        auto tag=mac(derive(root_,"integrity"),body);
        require(equal(tag,std::span<const Byte>(data).last(32)),"active record integrity failure");
        Reader r{body};
        r.magic(active_magic);
        require(equal(r.raw(32),id_),"active store identifier mismatch");
        require(r.text()==user,"active user mismatch");
        UserState s;
        s.version=r.u64();
        s.seed.value=r.array<32>();
        s.record_hash=r.array<32>();
        s.chain=r.array<32>();
        r.end();
        auto public_data=read_at(db_.n,"r-"+hex(s.record_hash),4096);
        require(equal(hash(public_data),s.record_hash),"public record integrity failure");
        auto p=parse_record(public_data);
        require(p.user==user&&p.version==s.version,"public version or user mismatch");
        require(equal(chain(p.previous_chain,s.record_hash),s.chain),"chain mismatch");
        Digest zero{};
        if(p.version==1)require(equal(p.previous,zero)&&equal(p.previous_chain,zero),"invalid initial history");
        else require(!equal(p.previous,zero),"missing predecessor");
        s.salt=p.salt;
        s.verifier=p.verifier;
        return s;
      }
      std::optional<UserState> load_user(std::string_view user)override{
        ready();
        return read_user(user);
      }
      void commit(std::string_view user,const UserState& next)override{
        ready();
        auto old=load_user(user);
        if(old&&next.version==1)throw Error("user already exists");
        std::unique_ptr<MemberLock> member;
        if(!old){
          // Membership may change only while this separate lock is held.
          // Drop the store lock first so a snapshot can scan members while
          // existing users continue to authenticate.
          prepare_member_lock(secret_.n);
          lock_.release();
          member=std::make_unique<MemberLock>(secret_.n);
          lock_.reacquire();
          old=load_user(user);
          if(old)throw Error("user already exists");
        }
        require((!old&&next.version==1)||(old&&old->version!=UINT64_MAX&&next.version==old->version+1),"non-monotonic user version");
        Writer p;
        p.raw(bytes(public_magic));
        p.text(user);
        p.u64(next.version);
        p.u32(1);
        p.u32(65536);
        p.u32(3);
        p.u32(1);
        p.raw(next.salt);
        p.raw(next.verifier);
        Digest zero{};
        p.raw(old?old->record_hash:zero);
        p.raw(old?old->chain:zero);
        auto record_hash=hash(p.data);
        auto name="r-"+hex(record_hash);
        if(exists_at(db_.n,name))require(equal(read_at(db_.n,name,4096),p.data),"public record collision");
        else write_new(db_.n,name,p.data);
        sync_dir(db_.n);
        Writer a;
        a.raw(bytes(active_magic));
        a.raw(id_);
        a.text(user);
        a.u64(next.version);
        a.raw(next.seed.value);
        a.raw(record_hash);
        a.raw(chain(old?old->chain:zero,record_hash));
        a.raw(mac(derive(root_,"integrity"),a.data));
        try{
          replace_active(secret_.n,account(user),a.data);
        }
        catch(const CommitUnclear&){
          uncertain_=true;
          throw;
        }
      }
      Bytes snapshot()override{
        ready();
        Writer w;
        w.raw(bytes("BRSNAP01"));
        w.u32(0); // Backfilled after the reachable history is validated.
        w.u32(0);w.text(".pair");w.blob(read_at(db_.n,".pair",64));
        w.u32(1);w.text(".root");w.blob(read_at(secret_.n,".root",128));
        prepare_member_lock(secret_.n);
        // Login commits replace active files in this directory. A readdir()
        // concurrent with those renames has no complete-list guarantee, so
        // observe namespace mutations and retry before accepting its names.
        Fd changes(inotify_init1(IN_CLOEXEC|IN_NONBLOCK));
        require(changes.n>=0,"cannot watch secret directory");
        auto watch_path="/proc/self/fd/"+std::to_string(secret_.n);
        require(inotify_add_watch(changes.n,watch_path.c_str(),
          IN_CREATE|IN_DELETE|IN_MOVED_FROM|IN_MOVED_TO|IN_DELETE_SELF|IN_MOVE_SELF)>=0,
          "cannot watch secret directory");
        auto changed_during_capture=[&]{
          bool changed=false;
          alignas(inotify_event) std::array<char,8192> events{};
          for(;;){
            auto n=read(changes.n,events.data(),events.size());
            if(n<0&&errno==EINTR)continue;
            if(n<0&&errno==EAGAIN)break;
            require(n>0,"cannot read secret directory changes");
            changed=true;
            for(std::size_t pos=0;pos<std::size_t(n);){
              require(std::size_t(n)-pos>=sizeof(inotify_event),"invalid directory change event");
              auto* event=reinterpret_cast<const inotify_event*>(events.data()+pos);
              require(!(event->mask&(IN_DELETE_SELF|IN_MOVE_SELF|IN_IGNORED)),"secret directory changed during snapshot");
              pos+=sizeof(inotify_event)+event->len;
              require(pos<=std::size_t(n),"invalid directory change event");
            }
          }
          return changed;
        };
        lock_.release();
        auto member=std::make_unique<MemberLock>(secret_.n);
        std::vector<std::string> snames;
        for(int attempt=0;;++attempt){
          snames.clear();
          std::size_t scanned=0;
          visit_names(secret_.n,[&](std::string_view n){
            require(++scanned<=1000000,"too many secret directory entries");
            if(content_name(n,'u')){
              require(snames.size()<1000000,"too many active users");
              snames.emplace_back(n);
            }
            else require(n==".root"||n==".ready"||n==".lock"||n==".members.lock"||n==".kdf-0"||n==".kdf-1"||n.starts_with(".tmp-"),"unexpected secret store file");
          });
          std::sort(snames.begin(),snames.end());
          lock_.reacquire();
          if(!changed_during_capture())break;
          require(attempt<7,"secret directory changed repeatedly during snapshot");
          lock_.release();
        }
        struct Head {std::string user;std::uint64_t version;Digest record,chain;};
        std::vector<Head> heads;
        std::set<std::string> reachable;
        const auto header_size=w.data.size();
        for(int attempt=0;;++attempt){
          heads.clear();
          erase(w.data.data()+header_size,w.data.size()-header_size);
          w.data.resize(header_size);
          lock_.release();
          for(auto&n:snames){
            auto active=read_at(secret_.n,n,512);
            Reader r{active};
            r.magic(active_magic);
            r.raw(32);
            auto user=r.text();
            require(account(user)==n,"snapshot account name mismatch");
            auto state=read_user(user);
            require(state.has_value(),"missing active state");
            heads.push_back({user,state->version,state->record_hash,state->chain});
            w.u32(1);w.text(n);w.blob(active);
          }
          lock_.reacquire();
          if(!changed_during_capture())break;
          require(attempt<7,"active records changed repeatedly during snapshot");
        }
        member.reset();
        // Active records and their authoritative heads are now fixed in w/heads.
        // Future commits add immutable public records and replace active files;
        // neither changes the bytes captured above or the old history chain.
        lock_.release();
        for(const auto& head:heads){
          auto record=head.record;
          auto previous_chain=head.chain;
          for(auto version=head.version;version>0;--version){
            require(reachable.size()<1000000,"history too large");
            auto name="r-"+hex(record);
            auto data=read_at(db_.n,name,4096);
            require(equal(hash(data),record),"history record hash mismatch");
            auto p=parse_record(data);
            require(p.user==head.user&&p.version==version&&equal(chain(p.previous_chain,record),previous_chain),"history chain mismatch");
            reachable.insert(name);
            record=p.previous;
            previous_chain=p.previous_chain;
          }
          Digest zero{};
          require(equal(record,zero)&&equal(previous_chain,zero),"invalid initial history");
        }
        const auto count=2+heads.size()+reachable.size();
        require(count<=1000000,"too many snapshot records");
        for(auto&n:reachable){
          w.u32(0);
          w.text(n);
          w.blob(read_at(db_.n,n,4096));
        }
        for(int i=0;i<4;++i)w.data[8+i]=Byte(static_cast<std::uint32_t>(count)>>(24-8*i));
        return w.data;
      }
    };
  }
  LocalSecretStore::LocalSecretStore(Paths p):paths_(normalized(p)){
    initialize_crypto();
  }
  void LocalSecretStore::validate_external(const std::filesystem::path& p)const{
    external(p,paths_);
  }
  void LocalSecretStore::initialize(const Paths& input){
    initialize_crypto();
    auto p=normalized(input);
    auto db=open_dir(p.db,true),secret=open_dir(p.secrets,true);
    Lock lock(p.db<p.secrets?db.n:secret.n,p.db<p.secrets?secret.n:db.n);
    empty(db.n);
    empty(secret.n);
    auto id=random_key();
    auto root=random_key();
    Writer rw;
    rw.raw(bytes(root_magic));
    rw.raw(id.value);
    rw.raw(root.value);
    write_new(secret.n,".root",rw.data);
    Writer pw;
    pw.raw(bytes(pair_magic));
    pw.raw(id.value);
    write_new(db.n,".pair",pw.data);
    sync_dir(db.n);
    sync_dir(secret.n);
    write_new(db.n,".ready",id.value);
    sync_dir(db.n);
    replace_active(secret.n,".ready",id.value);
  }
  std::unique_ptr<StoreTransaction> LocalSecretStore::transaction(){
    auto db=open_dir(paths_.db),secret=open_dir(paths_.secrets);
    return std::make_unique<Transaction>(std::move(db),std::move(secret));
  }
  void LocalSecretStore::restore(const Paths& input,const std::filesystem::path& backup,const std::filesystem::path& key_path){
    initialize_crypto();
    auto p=normalized(input);
    external(backup,p);
    external(key_path,p);
    auto keybytes=read_external(key_path,32);
    require(keybytes.size()==32,"invalid recovery key length");
    Key key;
    std::copy(keybytes.begin(),keybytes.end(),key.value.begin());
    auto encrypted=read_external(backup,snapshot_limit+48);
    Reader enc{encrypted};
    enc.magic("BRBACK01");
    auto plain=unseal(key,enc.raw(encrypted.size()-8));
    Reader r{plain};
    r.magic("BRSNAP01");
    auto count=r.u32();
    require(count>=2&&count<=1000000,"invalid snapshot record count");
    struct Entry{
      std::uint32_t kind;
      std::string name;
      Bytes data;
    };
    std::vector<Entry> entries;
    std::set<std::pair<std::uint32_t,std::string>> seen;
    bool hasroot=false,haspair=false;
    for(std::uint32_t i=0;i<count;++i){
      auto kind=r.u32();
      require(kind<=1,"invalid snapshot section");
      auto name=r.text(66);
      require(kind?(name==".root"||content_name(name,'u')):(name==".pair"||content_name(name,'r')),"invalid snapshot file name");
      require(seen.emplace(kind,name).second,"duplicate snapshot entry");
      auto data=r.blob(kind?512:4096);
      hasroot|=kind==1&&name==".root";
      haspair|=kind==0&&name==".pair";
      entries.push_back({
        kind,std::move(name),std::move(data)
      });
    }
    r.end();
    require(hasroot&&haspair,"incomplete snapshot");
    // Validate all contents before creating any destination files.
    Digest id{};
    Key root;
    for(auto&e:entries)if(e.kind&&e.name==".root"){
      Reader rr{e.data};
      rr.magic(root_magic);
      id=rr.array<32>();
      root.value=rr.array<32>();
      rr.end();
    }
    std::map<std::string,const Entry*> public_index;
    for(auto& e:entries)if(e.kind==0&&content_name(e.name,'r'))public_index.emplace(e.name,&e);
    for(auto&e:entries){
      if(!e.kind&&e.name==".pair"){
        Reader rr{e.data};
        rr.magic(pair_magic);
        require(equal(rr.raw(32),id),"snapshot store mismatch");
        rr.end();
      }
      else if(!e.kind){
        parse_record(e.data);
        require(e.name=="r-"+hex(hash(e.data)),"snapshot record hash mismatch");
      }
      else if(e.name!=".root"){
        require(e.data.size()>=32,"truncated snapshot active record");
        auto body=std::span<const Byte>(e.data).first(e.data.size()-32);
        require(equal(mac(derive(root,"integrity"),body),std::span<const Byte>(e.data).last(32)),"snapshot integrity failure");
        Reader rr{body};
        rr.magic(active_magic);
        require(equal(rr.raw(32),id),"snapshot active store mismatch");
        auto user=rr.text();
        validate_user(user);
        require(account(user)==e.name,"snapshot user mismatch");
        auto version=rr.u64();
        rr.raw(32);
        auto ph=rr.array<32>();
        auto ch=rr.array<32>();
        rr.end();
        require(version>0&&version<=public_index.size(),"invalid snapshot history length");
        for(auto expected=version;expected>0;--expected){
          auto it=public_index.find("r-"+hex(ph));
          require(it!=public_index.end(),"snapshot predecessor missing");
          require(equal(hash(it->second->data),ph),"snapshot history hash mismatch");
          auto record=parse_record(it->second->data);
          require(record.user==user&&record.version==expected&&equal(chain(record.previous_chain,ph),ch),"snapshot history chain mismatch");
          ph=record.previous;
          ch=record.previous_chain;
        }
        Digest zero{};
        require(equal(ph,zero)&&equal(ch,zero),"invalid snapshot initial history");
      }
    }
    auto db=open_dir(p.db,true),secret=open_dir(p.secrets,true);
    Lock lock(p.db<p.secrets?db.n:secret.n,p.db<p.secrets?secret.n:db.n);
    empty(db.n);
    empty(secret.n);
    for(auto&e:entries){
      write_new(e.kind?secret.n:db.n,e.name,e.data);
    }
    sync_dir(db.n);
    sync_dir(secret.n);
    write_new(db.n,".ready",id);
    sync_dir(db.n);
    replace_active(secret.n,".ready",id);
  }
}
