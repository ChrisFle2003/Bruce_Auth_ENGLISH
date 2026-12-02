#pragma once
#include "codec.hpp"
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <algorithm>
#include <filesystem>
#include <mutex>
namespace bruce::auth::detail {
  struct Fd {
    int n=-1;
    explicit Fd(int x=-1):n(x){}
    ~Fd(){
      if(n>=0)::close(n);
    }
    Fd(Fd&&o)noexcept:n(o.n){
      o.n=-1;
    }
    Fd&operator=(Fd&&o)noexcept{
      if(this!=&o){
        if(n>=0)::close(n);
        n=o.n;
        o.n=-1;
      }
      return *this;
    }
    Fd(const Fd&)=delete;
    Fd&operator=(const Fd&)=delete;
  };
  inline void require(bool b,const char* msg){
    if(!b)throw Error(msg);
  }
  inline std::filesystem::path checked_path(const std::filesystem::path& p){
    require(!p.empty(),"empty path");
    for(auto& part:p)require(part!="..","parent path components are not allowed");
    auto result=std::filesystem::absolute(p).lexically_normal();
    while(result!=result.root_path()&&result.filename().empty())result=result.parent_path();
    return result;
  }
  inline bool beneath(const std::filesystem::path&a,const std::filesystem::path&b){
    auto i=a.begin(),j=b.begin();
    for(;i!=a.end();++i,++j)if(j==b.end()||*i!=*j)return false;
    return true;
  }
  inline Paths normalized(const Paths&p){
    Paths q{
      checked_path(p.db),checked_path(p.secrets)
    };
    require(!beneath(q.db,q.secrets)&&!beneath(q.secrets,q.db),"store roots must not overlap");
    return q;
  }
  inline Fd open_dir(const std::filesystem::path& path,bool create=false,bool protect=true){
    auto p=checked_path(path);
    Fd fd(::open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    require(fd.n>=0,"cannot open filesystem root");
    for(auto it=p.begin();it!=p.end();++it){
      if(*it=="/"||*it==".")continue;
      auto next=it;
      ++next;
      const bool last=next==p.end();
      auto name=it->string();
      bool created=false;
      if(create&&last){
        if(mkdirat(fd.n,name.c_str(),0700)==0)created=true;
        else if(errno!=EEXIST)throw Error("cannot create store directory");
        if(fsync(fd.n)!=0)throw Error("cannot sync parent directory");
      }
      Fd child(openat(fd.n,name.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
      require(child.n>=0,"cannot open directory without symlinks");
      if(created)require(fchmod(child.n,0700)==0,"cannot set store directory permissions");
      fd=std::move(child);
    }
    struct stat st{};
    require(fstat(fd.n,&st)==0,"cannot stat directory");
    if(protect)require(st.st_uid==geteuid()&&(st.st_mode&0777)==0700,"store directory must be owned by this user with mode 0700");
    return fd;
  }
  inline void safe_file(int fd){
    struct stat st{};
    require(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_uid==geteuid()&&(st.st_mode&0777)==0600&&st.st_nlink==1,"file must be a single-link regular file owned by this user with mode 0600");
  }
  // Only for the empty, cooperative lock files. A held O_PATH descriptor makes
  // chmod target the inspected inode even if its directory entry is replaced.
  inline Fd open_legacy_lock(int dir,std::string_view name){
    auto label=std::string(name);
    Fd path(openat(dir,label.c_str(),O_PATH|O_NOFOLLOW|O_CLOEXEC));
    require(path.n>=0,"cannot inspect lock file; manual recovery required");
    struct stat before{};
    require(fstat(path.n,&before)==0&&S_ISREG(before.st_mode)&&
            before.st_uid==geteuid()&&before.st_nlink==1&&before.st_size==0&&
            ((before.st_mode&07777)&~0600)==0,
            "unsafe lock file; manual recovery required");
    const bool repaired=(before.st_mode&0777)!=0600;
    if(repaired){
#ifdef SYS_fchmodat2
      require(syscall(SYS_fchmodat2,path.n,"",0600,AT_EMPTY_PATH)==0,
              "cannot repair lock permissions; manual recovery required");
#else
      throw Error("inode-bound permission repair unavailable; manual recovery required");
#endif
    }
    struct stat after{};
    require(fstat(path.n,&after)==0&&after.st_dev==before.st_dev&&
            after.st_ino==before.st_ino&&after.st_uid==geteuid()&&
            S_ISREG(after.st_mode)&&after.st_nlink==1&&after.st_size==0&&
            (after.st_mode&07777)==0600,
            "lock file changed during repair; manual recovery required");
    Fd fd(openat(dir,label.c_str(),O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));
    require(fd.n>=0,"cannot reopen lock file; manual recovery required");
    safe_file(fd.n);
    struct stat reopened{};
    require(fstat(fd.n,&reopened)==0&&reopened.st_dev==before.st_dev&&
            reopened.st_ino==before.st_ino&&reopened.st_size==0,
            "lock file changed during repair; manual recovery required");
    if(repaired)require(fsync(fd.n)==0,
                        "lock permission durability unclear; manual recovery required");
    return fd;
  }
  inline Bytes read_at(int dir,std::string_view name,std::size_t limit){
    Fd fd(openat(dir,std::string(name).c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));
    require(fd.n>=0,"cannot open store file");
    safe_file(fd.n);
    struct stat st{};
    require(fstat(fd.n,&st)==0&&st.st_size>=0&&std::uint64_t(st.st_size)<=limit,"oversized store file");
    Bytes out;
    out.reserve(static_cast<std::size_t>(st.st_size));
    std::array<Byte,4096> chunk{};
    struct WipeChunk{
      std::array<Byte,4096>& buffer;
      ~WipeChunk(){
        erase(buffer.data(),buffer.size());
      }
    }
    wipe{chunk};
    for(;;){
      auto n=read(fd.n,chunk.data(),chunk.size());
      if(n<0){
        if(errno==EINTR)continue;
        throw Error("file read failed");
      }
      if(!n)break;
      require(std::size_t(n)<=limit-out.size(),"oversized store file");
      out.insert(out.end(),chunk.begin(),chunk.begin()+n);
      erase(chunk.data(),chunk.size());
    }
    return out;
  }
  inline bool exists_at(int dir,std::string_view name){
    struct stat st{};
    if(fstatat(dir,std::string(name).c_str(),&st,AT_SYMLINK_NOFOLLOW)==0)return true;
    if(errno==ENOENT)return false;
    throw Error("cannot inspect store file");
  }
  inline void sync_dir(int fd){
    require(fsync(fd)==0,"directory synchronization failed");
  }
  inline void write_new(int dir,std::string_view name,std::span<const Byte> data){
    Fd fd(openat(dir,std::string(name).c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    require(fd.n>=0,"cannot exclusively create output file");
    require(fchmod(fd.n,0600)==0,"cannot set output file permissions");
    safe_file(fd.n);
    std::size_t pos=0;
    while(pos<data.size()){
      auto n=write(fd.n,data.data()+pos,data.size()-pos);
      if(n<0&&errno==EINTR)continue;
      require(n>0,"file write failed");
      pos+=std::size_t(n);
    }
    require(fsync(fd.n)==0,"file synchronization failed");
    int raw=fd.n;
    fd.n=-1;
    require(close(raw)==0,"file close failed");
  }
  inline void replace_active(int dir,std::string_view name,std::span<const Byte> data){
    auto tmp=".tmp-"+hex(random_salt());
    try{
      write_new(dir,tmp,data);
      require(renameat(dir,tmp.c_str(),dir,std::string(name).c_str())==0,"active record replacement failed");
    }
    catch(...){
      unlinkat(dir,tmp.c_str(),0);
      throw;
    }
    if(fsync(dir)!=0)throw CommitUnclear("active commit durability is unclear; reopen the store before retrying");
  }
  template<class Visitor> void visit_names(int dir,Visitor&& visit){
    Fd scan(openat(dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    require(scan.n>=0,"cannot scan store");
    DIR* raw=fdopendir(scan.n);
    require(raw!=nullptr,"cannot enumerate store");
    scan.n=-1;
    struct CloseDir{
      void operator()(DIR* d)const{
        closedir(d);
      }
    };
    std::unique_ptr<DIR,CloseDir> guard(raw);
    errno=0;
    while(auto* e=readdir(raw)){
      std::string_view n=e->d_name;
      if(n!="."&&n!="..")visit(n);
      errno=0;
    }
    require(errno==0,"directory enumeration failed");
  }
  inline std::mutex local_mutex;
  inline std::mutex membership_mutex;
  inline void prepare_member_lock(int dir){
    // Called with the global store lock held. Publish only after permissions
    // and contents are durable; an interrupted preparation leaves .tmp-*.
    if(exists_at(dir,".members.lock")){
      (void)open_legacy_lock(dir,".members.lock");
      return;
    }
    auto tmp=".tmp-member-"+hex(random_salt());
    try{
      write_new(dir,tmp,std::span<const Byte>{});
      require(renameat(dir,tmp.c_str(),dir,".members.lock")==0,"cannot publish membership lock");
    }catch(...){unlinkat(dir,tmp.c_str(),0);throw;}
  }
  struct MemberLock {
    std::unique_lock<std::mutex> local{membership_mutex};
    Fd fd;
    explicit MemberLock(int dir){
      fd=Fd(openat(dir,".members.lock",O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));
      require(fd.n>=0,"cannot open membership lock");
      safe_file(fd.n);
      while(flock(fd.n,LOCK_EX)!=0){
        if(errno!=EINTR)throw Error("membership locking failed");
      }
    }
  };
  struct Lock {
    std::unique_lock<std::mutex> local{local_mutex};
    Fd first,second;
    explicit Lock(int a,int b=-1){
      first=acquire(a);
      if(b>=0)second=acquire(b);
    }
    static Fd acquire(int dir){
      bool created=false;
      Fd fd(openat(dir,".lock",O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK,0600));
      if(fd.n>=0)created=true;
      else if(errno==EEXIST)fd=Fd(openat(dir,".lock",O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK));
      require(fd.n>=0,"cannot open store lock");
      if(created)require(fchmod(fd.n,0600)==0,"cannot set store lock permissions");
      safe_file(fd.n);
      while(flock(fd.n,LOCK_EX)!=0){
        if(errno!=EINTR)throw Error("store locking failed");
      }
      return fd;
    }
    void release(){
      if(!local.owns_lock())return;
      if(second.n>=0)require(flock(second.n,LOCK_UN)==0,"store unlocking failed");
      require(flock(first.n,LOCK_UN)==0,"store unlocking failed");
      local.unlock();
    }
    void reacquire(){
      if(local.owns_lock())return;
      require(second.n<0,"cannot reacquire multi-directory lock");
      local.lock();
      while(flock(first.n,LOCK_EX)!=0){
        if(errno!=EINTR){local.unlock();throw Error("store locking failed");}
      }
    }
  };
  inline bool content_name(std::string_view s,char prefix){
    if(s.size()!=66||s[0]!=prefix||s[1]!='-')return false;
    for(auto c:s.substr(2))if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    return true;
  }
  inline void empty(int dir){
    visit_names(dir,[](std::string_view n){require(n==".lock","destination must be empty");});
  }
  inline void external(const std::filesystem::path&p,const Paths& roots){
    auto q=checked_path(p);
    require(!beneath(roots.db,q)&&!beneath(roots.secrets,q),"backup and recovery key must be outside store roots");
  }
  inline Bytes read_external(const std::filesystem::path&p,std::size_t limit){
    auto q=checked_path(p);
    auto d=open_dir(q.parent_path(),false,false);
    return read_at(d.n,q.filename().string(),limit);
  }
  inline void write_external(const std::filesystem::path&p,std::span<const Byte> data){
    auto q=checked_path(p);
    auto d=open_dir(q.parent_path(),false,false);
    write_new(d.n,q.filename().string(),data);
    sync_dir(d.n);
  }
}
