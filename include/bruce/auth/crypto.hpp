#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
namespace bruce::auth {
  using Byte = unsigned char;
  void erase(void* p, std::size_t n) noexcept;
  template<class T> struct SecureAllocator : std::allocator<T> {
    using value_type=T;
    SecureAllocator()=default;
    template<class U> SecureAllocator(const SecureAllocator<U>&) noexcept {}
    T* allocate(std::size_t n) {
      return std::allocator<T>{}
      .allocate(n);
    }
    void deallocate(T* p,std::size_t n) noexcept {
      erase(p,n*sizeof(T));
      std::allocator<T>{}
      .deallocate(p,n);
    }
    template<class U> bool operator==(const SecureAllocator<U>&) const noexcept{
      return true;
    }
  };
  using Bytes=std::vector<Byte,SecureAllocator<Byte>>;
  using Digest=std::array<Byte,32>;
  using Salt=std::array<Byte,16>;
  struct Key {
    std::array<Byte,32> value{};
    ~Key(){
      erase(value.data(),value.size());
    }
    Byte* data(){
      return value.data();
    }
    const Byte* data() const{
      return value.data();
    }
  };
  using Vector=std::vector<std::int16_t,SecureAllocator<std::int16_t>>;
  struct Error:std::runtime_error {
    using std::runtime_error::runtime_error;
  };
  struct CommitUnclear:Error {
    using Error::Error;
  };
  void initialize_crypto();
  Bytes bytes(std::string_view s);
  void validate_user(std::string_view user);
  void validate_password(std::span<const Byte> password);
  Digest hash(std::span<const Byte> data);
  Digest mac(const Key& key,std::span<const Byte> data);
  Key derive(const Key& root,std::string_view domain,std::string_view user={});
  Key random_key();
  Salt random_salt();
  bool equal(std::span<const Byte> a,std::span<const Byte> b);
  std::string hex(std::span<const Byte> data);
  Digest file_digest(const std::filesystem::path& path);
  Digest fingerprint(std::string_view user,std::span<const Byte> password,const Digest& file);
  Vector embedding(const Key& seed,const Digest& f,std::uint64_t version);
  Digest verifier(const Key& root,const Key& seed,std::string_view user,std::span<const Byte> password,const Digest& file,std::uint64_t version,const Salt& salt,bool with_embedding=true);
  Bytes seal(const Key& key,std::span<const Byte> plaintext);
  Bytes unseal(const Key& key,std::span<const Byte> ciphertext);
}
