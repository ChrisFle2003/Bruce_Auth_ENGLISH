#include "bruce/auth/crypto.hpp"
#include <iostream>
#include <stdexcept>
using namespace bruce::auth;
void check(bool v) {
  if (!v) throw std::runtime_error("check failed");
}
int main() {
  try {
    initialize_crypto();
    Key root{}, seed{};
    Digest file{};
    Salt salt{};
    auto f = fingerprint("Alice", bytes("password"), file);
    auto v = embedding(seed, f, 1);
    check(v.size() == 1024);
    check(hex(f)=="d8b641bb11b52fd68ff2801a0f978fc2c2c500fe8ca1e10ca02c197a068dc8c5");
    check(v[0]==-10020 && v[1]==4327 && v[2]==31754 && v[3]==-27544);
    Bytes encoded;
    for(auto x:v){
      auto u=static_cast<std::uint16_t>(x);
      encoded.push_back(Byte(u>>8));
      encoded.push_back(Byte(u));
    }
    check(hex(hash(encoded))=="cb26b0c16bc59a6bdf94f271e7e1758a27cb59b3be5b7c0547a5aaf77db95e4a");
    auto a = verifier(root, seed, "Alice", bytes("password"), file, 1, salt);
    auto b = verifier(root, seed, "Alice", bytes("password"), file, 1, salt);
    check(equal(a,b));
    check(hex(a)=="d57a9520404faaf3ac1c3aad5fa1fb00fccf5c3ab6a397a421e212b9e83d502f");
    check(!equal(a,verifier(root,seed,"Alice",bytes("wrong"),file,1,salt)));
    check(!equal(a,verifier(root,seed,"Alice",bytes("password"),file,2,salt)));
    check(!equal(f,fingerprint("Alice",bytes("password!"),file)));
    std::cout << "crypto: 10 checks passed\n";
  }
  catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
  }
}
