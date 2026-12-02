#pragma once
#include "bruce/auth/crypto.hpp"
#include <algorithm>
namespace bruce::auth::detail {
  inline constexpr std::size_t snapshot_limit=256u*1024u*1024u;
  inline Bytes frame_backup(std::span<const Byte> encrypted){
    if(encrypted.size()<40||encrypted.size()>snapshot_limit+40)throw Error("invalid encrypted backup length");
    Bytes envelope;
    envelope.reserve(encrypted.size()+8);
    for(auto c:bytes("BRBACK01"))envelope.push_back(c);
    for(auto c:encrypted)envelope.push_back(c);
    return envelope;
  }
  struct Writer {
    Bytes data;
    void raw(std::span<const Byte> b){
      if(data.size()>snapshot_limit||b.size()>snapshot_limit-data.size())throw Error("record too large");
      for(auto c:b)data.push_back(c);
    }
    void u32(std::uint32_t x){
      std::array<Byte,4> b{};
      for(int i=0;i<4;++i)b[i]=Byte(x>>(8*(3-i)));
      raw(b);
    }
    void u64(std::uint64_t x){
      std::array<Byte,8> b{};
      for(int i=0;i<8;++i)b[i]=Byte(x>>(8*(7-i)));
      raw(b);
    }
    void text(std::string_view s){
      if(s.size()>65536)throw Error("string too large");
      u32(static_cast<std::uint32_t>(s.size()));
      raw(bytes(s));
    }
    void blob(std::span<const Byte> b){
      if(b.size()>snapshot_limit)throw Error("blob too large");
      u32(static_cast<std::uint32_t>(b.size()));
      raw(b);
    }
  };
  struct Reader {
    std::span<const Byte> data;
    std::size_t pos=0;
    std::span<const Byte> raw(std::size_t n){
      if(n>data.size()-pos)throw Error("truncated record");
      auto b=data.subspan(pos,n);
      pos+=n;
      return b;
    }
    std::uint32_t u32(){
      std::uint32_t x=0;
      for(auto c:raw(4))x=(x<<8)|c;
      return x;
    }
    std::uint64_t u64(){
      std::uint64_t x=0;
      for(auto c:raw(8))x=(x<<8)|c;
      return x;
    }
    std::string text(std::size_t max=64){
      auto n=u32();
      if(n>max)throw Error("oversized string");
      auto s=raw(n);
      return std::string(s.begin(),s.end());
    }
    Bytes blob(std::size_t max){
      auto n=u32();
      if(n>max)throw Error("oversized blob");
      auto s=raw(n);
      return Bytes(s.begin(),s.end());
    }
    template<std::size_t N> std::array<Byte,N> array(){
      std::array<Byte,N>a{};
      auto b=raw(N);
      std::copy(b.begin(),b.end(),a.begin());
      return a;
    }
    void magic(std::string_view expected){
      auto b=raw(expected.size());
      if(!equal(b,bytes(expected)))throw Error("unsupported record version");
    }
    void end(){
      if(pos!=data.size())throw Error("trailing record data");
    }
  };
  inline Writer domain(std::string_view name){
    Writer w;
    w.text("bruce-auth-v1");
    w.text(name);
    return w;
  }
}
