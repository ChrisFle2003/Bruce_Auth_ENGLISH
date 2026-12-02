#include "bruce/auth/crypto.hpp"
#include "codec.hpp"
#include <sodium.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <mutex>
namespace bruce::auth {
  void erase(void* p,std::size_t n) noexcept {
    if(n)sodium_memzero(p,n);
  }
  void initialize_crypto(){
    static std::once_flag flag;
    std::call_once(flag,[]{
      if(sodium_init()<0)throw Error("libsodium initialization failed");
    });
  }
  Bytes bytes(std::string_view s){
    return Bytes(s.begin(),s.end());
  }
  void validate_user(std::string_view u){
    if(u.empty()||u.size()>64)throw Error("invalid user name");
    for(unsigned char c:u)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))throw Error("invalid user name");
  }
  void validate_password(std::span<const Byte> p){
    if(p.empty()||p.size()>1024)throw Error("password must contain 1..1024 bytes");
  }
  Digest hash(std::span<const Byte> b){
    initialize_crypto();
    Digest out{};
    crypto_hash_sha256(out.data(),b.data(),b.size());
    return out;
  }
  Digest mac(const Key& k,std::span<const Byte> b){
    initialize_crypto();
    Digest out{};
    crypto_auth_hmacsha256(out.data(),b.data(),b.size(),k.data());
    return out;
  }
  Key derive(const Key& root,std::string_view d,std::string_view u){
    auto w=detail::domain(d);
    w.text(u);
    Key k;
    k.value=mac(root,w.data);
    return k;
  }
  Key random_key(){
    initialize_crypto();
    Key k;
    randombytes_buf(k.data(),32);
    return k;
  }
  Salt random_salt(){
    initialize_crypto();
    Salt s{};
    randombytes_buf(s.data(),s.size());
    return s;
  }
  bool equal(std::span<const Byte>a,std::span<const Byte>b){
    return a.size()==b.size()&&sodium_memcmp(a.data(),b.data(),a.size())==0;
  }
  std::string hex(std::span<const Byte>b){
    constexpr char digits[]="0123456789abcdef";
    std::string s;
    for(auto c:b){
      s+=digits[c>>4];
      s+=digits[c&15];
    }
    return s;
  }
  Digest file_digest(const std::filesystem::path& path){
    initialize_crypto();
    int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)throw Error("cannot open factor file");
    struct Close{
      int fd;
      ~Close(){
        ::close(fd);
      }
    }
    close{fd};
    struct stat st{};
    constexpr std::uint64_t limit=1ull<<30;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0||std::uint64_t(st.st_size)>limit)throw Error("factor must be a regular file of at most 1 GiB");
    auto* state=static_cast<crypto_hash_sha256_state*>(sodium_malloc(crypto_hash_sha256_statebytes()));
    if(!state)throw Error("hash allocation failed");
    std::unique_ptr<crypto_hash_sha256_state,decltype(&sodium_free)> guard(state,sodium_free);
    crypto_hash_sha256_init(state);
    Bytes buffer(65536);
    std::uint64_t total=0;
    for(;;){
      auto n=read(fd,buffer.data(),buffer.size());
      if(n<0){
        if(errno==EINTR)continue;
        throw Error("factor read failed");
      }
      if(!n)break;
      total+=std::uint64_t(n);
      if(total>limit)throw Error("factor exceeds 1 GiB");
      crypto_hash_sha256_update(state,buffer.data(),static_cast<unsigned long long>(n));
    }
    Digest out{};
    crypto_hash_sha256_final(state,out.data());
    return out;
  }
  Digest fingerprint(std::string_view u,std::span<const Byte> p,const Digest& f){
    validate_user(u);
    validate_password(p);
    auto w=detail::domain("fingerprint");
    w.text(u);
    w.blob(p);
    w.raw(f);
    return hash(w.data);
  }
  Vector embedding(const Key& seed,const Digest& f,std::uint64_t version){
    Vector out;
    out.reserve(1024);
    const unsigned r=f[0]&15u;
    for(std::uint32_t block=0;block<64;++block){
      auto w=detail::domain("embedding");
      w.raw(f);
      w.u64(version);
      w.u32(block);
      auto b=mac(seed,w.data);
      for(std::size_t i=0;i<32;i+=2){
        std::uint32_t x=(std::uint32_t(b[i])<<8)|b[i+1];
        x=((x<<r)|(x>>((16-r)&15u)))&65535u;
        out.push_back(static_cast<std::int16_t>(x<=32767?std::int32_t(x):std::int32_t(x)-65536));
      }
      erase(b.data(),b.size());
    }
    return out;
  }
  Digest verifier(const Key& root,const Key& seed,std::string_view u,std::span<const Byte> p,const Digest& file,std::uint64_t version,const Salt& salt,bool with_embedding){
    auto f=fingerprint(u,p,file);
    struct Wipe{
      Digest& d;
      ~Wipe(){
        erase(d.data(),d.size());
      }
    }
    wf{f};
    auto w=detail::domain(with_embedding?"credential":"baseline");
    w.text(u);
    w.u64(version);
    w.raw(f);
    if(with_embedding){
      auto v=embedding(seed,f,version);
      for(auto x:v){
        auto n=static_cast<std::uint16_t>(x);
        w.data.push_back(Byte(n>>8));
        w.data.push_back(Byte(n));
      }
    }
    if(!with_embedding){
      auto input=detail::domain("baseline-state");
      input.raw(f);
      input.u64(version);
      auto state_binding=mac(seed,input.data);
      w.raw(state_binding);
      erase(state_binding.data(),state_binding.size());
    }
    auto pepper=derive(root,"pepper",u);
    auto pre=mac(pepper,w.data);
    Wipe wp{pre};
    Digest out{};
    if(crypto_pwhash(out.data(),out.size(),reinterpret_cast<const char*>(pre.data()),pre.size(),salt.data(),3,64u*1024u*1024u,crypto_pwhash_ALG_ARGON2ID13)!=0)throw Error("Argon2id allocation or computation failed");
    return out;
  }
  Bytes seal(const Key& k,std::span<const Byte> p){
    initialize_crypto();
    if(p.size()>detail::snapshot_limit)throw Error("backup plaintext exceeds size limit");
    Bytes out(24+16+p.size());
    randombytes_buf(out.data(),24);
    if(crypto_secretbox_easy(out.data()+24,p.data(),p.size(),out.data(),k.data()))throw Error("backup encryption failed");
    return out;
  }
  Bytes unseal(const Key& k,std::span<const Byte> c){
    initialize_crypto();
    if(c.size()<40||c.size()>detail::snapshot_limit+40)throw Error("invalid encrypted backup length");
    Bytes out(c.size()-40);
    if(crypto_secretbox_open_easy(out.data(),c.data()+24,c.size()-24,c.data(),k.data()))throw Error("backup authentication failed");
    return out;
  }
}
