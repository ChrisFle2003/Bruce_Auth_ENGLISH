#include "codec.hpp"
#include <iostream>
using namespace bruce::auth;
using namespace bruce::auth::detail;
void check(bool v){
  if(!v)throw Error("codec assertion failed");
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
  try{
    Writer w;
    w.u32(0x01020304);
    w.u64(0x0102030405060708ull);
    w.text("x");
    check(hex(w.data)=="0102030401020304050607080000000178");
    Reader r{w.data};
    check(r.u32()==0x01020304&&r.u64()==0x0102030405060708ull&&r.text()=="x");
    r.end();
    rejects([&]{
      r.u32();
    });
    {
      Writer full;
      full.data.resize(snapshot_limit);
      rejects([&]{
        full.u32(1);
      });
    }
    {
      Bytes encrypted(snapshot_limit+40);
      auto envelope=frame_backup(encrypted);
      check(envelope.size()==snapshot_limit+48);
      check(equal(std::span<const Byte>(envelope).first(8),bytes("BRBACK01")));
    }
    std::cout<<"codec: canonical encoding, truncation and allocation limits passed\n";
  }
  catch(const std::exception&e){
    std::cerr<<e.what()<<'\n';
    return 1;
  }
}
