#pragma once
#include "crypto.hpp"
#include <optional>
namespace bruce::auth {
  struct Paths {
    std::filesystem::path db,secrets;
  };
  struct UserState {
    std::uint64_t version=0;
    Key seed;
    Salt salt{};
    Digest verifier{},record_hash{},chain{};
  };
  class ComputePermit {
    public:
    virtual ~ComputePermit()=default;
  };
  class StoreTransaction {
    public:
    virtual ~StoreTransaction()=default;
    virtual const Key& root_key() const=0;
    virtual std::unique_ptr<ComputePermit> pause_for_compute(){return std::make_unique<ComputePermit>();}
    virtual std::optional<UserState> load_user(std::string_view user)=0;
    virtual void commit(std::string_view user,const UserState& next)=0;
    virtual Bytes snapshot()=0;
  };
  class SecretStore {
    public:
    virtual ~SecretStore()=default;
    virtual std::unique_ptr<StoreTransaction> transaction()=0;
    virtual void validate_external(const std::filesystem::path& path) const=0;
  };
  class LocalSecretStore final:public SecretStore {
    Paths paths_;
    public:
    explicit LocalSecretStore(Paths paths);
    static void initialize(const Paths& paths);
    static void restore(const Paths& paths,const std::filesystem::path& input,const std::filesystem::path& recovery_key);
    std::unique_ptr<StoreTransaction> transaction() override;
    void validate_external(const std::filesystem::path& path) const override;
    const Paths& paths() const{
      return paths_;
    }
  };
  struct Status {
    std::uint64_t version;
    std::string pipeline="bruce-auth-v1";
  };
  enum class LoginResult {
    rejected, advanced
  };
  class AuthService {
    SecretStore& store_;
    public:
    explicit AuthService(SecretStore& s):store_(s){}
    Status register_user(std::string_view user,std::span<const Byte> password,const Digest& factor);
    LoginResult authenticate_and_advance(std::string_view user,std::span<const Byte> password,const Digest& factor);
    Status status(std::string_view user);
    void backup(const std::filesystem::path& output,const std::filesystem::path& recovery_key_output);
  };
}
