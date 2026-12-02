#include "bruce/auth/auth.hpp"
#include "files.hpp"
namespace bruce::auth {
  Status AuthService::register_user(std::string_view user,std::span<const Byte> password,const Digest& factor){
    validate_user(user);
    validate_password(password);
    auto t=store_.transaction();
    if(t->load_user(user))throw Error("user already exists");
    UserState s;
    s.version=1;
    s.seed=random_key();
    s.salt=random_salt();
    auto permit=t->pause_for_compute();
    s.verifier=verifier(t->root_key(),s.seed,user,password,factor,s.version,s.salt);
    permit.reset();
    t->commit(user,s);
    return {1};
  }
  LoginResult AuthService::authenticate_and_advance(std::string_view user,std::span<const Byte> password,const Digest& factor){
    validate_user(user);
    validate_password(password);
    for(int attempt=0;attempt<8;++attempt){
      auto t=store_.transaction();
      auto s=t->load_user(user);
      if(!s)return LoginResult::rejected;
      auto permit=t->pause_for_compute();
      auto candidate=verifier(t->root_key(),s->seed,user,password,factor,s->version,s->salt);
      const bool valid=equal(candidate,s->verifier);
      erase(candidate.data(),candidate.size());
      UserState next;
      if(valid){
        if(s->version==UINT64_MAX)throw Error("user version exhausted");
        next.version=s->version+1;
        next.seed=random_key();
        next.salt=random_salt();
        next.verifier=verifier(t->root_key(),next.seed,user,password,factor,next.version,next.salt);
      }
      permit.reset();
      auto current=t->load_user(user);
      if(!current||current->version!=s->version||!equal(current->record_hash,s->record_hash)||
         !equal(current->chain,s->chain)||!equal(current->seed.value,s->seed.value))continue;
      if(!valid)return LoginResult::rejected;
      t->commit(user,next);
      return LoginResult::advanced;
    }
    throw Error("authentication state changed repeatedly; retry later");
  }
  Status AuthService::status(std::string_view user){
    validate_user(user);
    auto t=store_.transaction();
    auto s=t->load_user(user);
    if(!s)throw Error("unknown user");
    return {
      s->version
    };
  }
  void AuthService::backup(const std::filesystem::path& out,const std::filesystem::path& key_out){
    store_.validate_external(out);
    store_.validate_external(key_out);
    detail::require(detail::checked_path(out)!=detail::checked_path(key_out),"backup and recovery key paths must differ");
    auto t=store_.transaction();
    auto plain=t->snapshot();
    t.reset(); // The immutable snapshot is complete; external I/O needs no store lock.
    auto key=random_key();
    auto encrypted=seal(key,plain);
    auto envelope=detail::frame_backup(encrypted);
    // The key is durable before the backup becomes available. Never overwrite either file.
    detail::write_external(key_out,key.value);
    detail::write_external(out,envelope);
  }
}
