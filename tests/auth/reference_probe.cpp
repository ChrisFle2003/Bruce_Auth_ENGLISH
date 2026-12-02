#include "bruce/auth/auth.hpp"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sys/resource.h>
#include <unistd.h>

// Test-only executable. It emits derived values only for explicitly marked,
// artificial fixtures; it never opens a caller-supplied store or factor file.
using namespace bruce::auth;
namespace {
constexpr std::string_view password_marker = "ARTIFICIAL-TEST-ONLY:";
using Clock = std::chrono::steady_clock;

void require(bool condition, const char* message) {
  if (!condition) throw Error(message);
}
Bytes read_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  require(bool(input), "cannot read artificial fixture file");
  Bytes data{std::istreambuf_iterator<char>(input), {}};
  require(!input.bad(), "cannot finish reading artificial fixture file");
  return data;
}
Bytes encode_vector(const Vector& vector) {
  Bytes result;
  result.reserve(vector.size() * 2);
  for (auto signed_value : vector) {
    auto value = static_cast<std::uint16_t>(signed_value);
    result.push_back(Byte(value >> 8));
    result.push_back(Byte(value));
  }
  return result;
}
struct Input {
  Bytes data;
  std::size_t pos = 0;
  std::span<const Byte> take(std::size_t count) {
    require(count <= data.size() - pos, "truncated artificial fixture");
    auto result = std::span<const Byte>(data).subspan(pos, count);
    pos += count;
    return result;
  }
  std::uint64_t number(std::size_t count) {
    std::uint64_t value = 0;
    for (auto byte : take(count)) value = (value << 8) | byte;
    return value;
  }
  template<std::size_t N> std::array<Byte, N> array() {
    std::array<Byte, N> result{};
    auto value = take(N);
    std::copy(value.begin(), value.end(), result.begin());
    return result;
  }
};

// BRTEST01 + u32 count, then exactly 1216 bytes per fixture:
// u32 user_length, user[64], u32 password_length, password[1024],
// factor_digest[32], seed[32], root[32], salt[16], u64 version.
// Integers are big endian; unused user/password bytes must be zero.
void fixtures() {
  Input input;
  char byte;
  while (std::cin.get(byte)) {
    require(input.data.size() < 12 + 32 * 1216, "artificial fixture input too large");
    input.data.push_back(Byte(static_cast<unsigned char>(byte)));
  }
  require(!std::cin.bad(), "cannot read artificial fixtures");
  require(equal(input.take(8), bytes("BRTEST01")), "invalid artificial fixture marker");
  auto count = input.number(4);
  require(count > 0 && count <= 32, "invalid artificial fixture count");
  require(input.data.size() == 12 + count * 1216, "invalid artificial fixture length");
  std::cout << "{\"schema\":1,\"fixtures\":[";
  for (std::uint64_t index = 0; index < count; ++index) {
    auto user_size = input.number(4);
    auto user_field = input.take(64);
    require(user_size > 0 && user_size <= 64, "invalid artificial user length");
    std::string user(user_field.begin(), user_field.begin() + user_size);
    require(user.starts_with("artificial_"), "only artificial users are accepted");
    require(std::all_of(user_field.begin() + user_size, user_field.end(), [](Byte x) { return x == 0; }), "invalid artificial user padding");
    auto password_size = input.number(4);
    auto password_field = input.take(1024);
    require(password_size >= password_marker.size() && password_size <= 1024, "invalid artificial password length");
    auto password = password_field.first(password_size);
    require(equal(password.first(password_marker.size()), bytes(password_marker)), "only artificial passwords are accepted");
    require(std::all_of(password_field.begin() + password_size, password_field.end(), [](Byte x) { return x == 0; }), "invalid artificial password padding");
    auto factor = input.array<32>();
    Key seed, root;
    seed.value = input.array<32>();
    root.value = input.array<32>();
    auto salt = input.array<16>();
    auto version = input.number(8);
    auto fingerprint_value = fingerprint(user, password, factor);
    auto vector_bytes = encode_vector(embedding(seed, fingerprint_value, version));
    auto credential = verifier(root, seed, user, password, factor, version, salt, true);
    auto baseline = verifier(root, seed, user, password, factor, version, salt, false);
    if (index) std::cout << ',';
    std::cout << "{\"fingerprint\":\"" << hex(fingerprint_value)
              << "\",\"vector_sha256\":\"" << hex(hash(vector_bytes))
              << "\",\"verifier\":\"" << hex(credential)
              << "\",\"baseline_verifier\":\"" << hex(baseline) << "\"}";
    erase(fingerprint_value.data(), fingerprint_value.size());
    erase(credential.data(), credential.size());
    erase(baseline.data(), baseline.size());
  }
  std::cout << "]}\n";
}

struct TemporaryDirectory {
  std::filesystem::path path;
  TemporaryDirectory() {
    std::string pattern = "/tmp/bruce-auth-artificial-reference-XXXXXX";
    require(::mkdtemp(pattern.data()) != nullptr, "cannot create artificial test directory");
    path = pattern;
  }
  ~TemporaryDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};
struct Artifact {
  std::string label;
  Bytes value;
};
void add_artifact(std::vector<Artifact>& artifacts, std::string label, std::span<const Byte> value) {
  require(value.size() >= 16, "artificial secret scan requires meaningful patterns");
  artifacts.push_back({label, Bytes(value.begin(), value.end())});
  artifacts.push_back({label + " (hex)", bytes(hex(value))});
  auto upper = hex(value);
  std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  artifacts.push_back({label + " (upper hex)", bytes(upper)});
}
void check_artifacts(std::span<const Byte> data, const std::vector<Artifact>& artifacts) {
  for (const auto& artifact : artifacts) {
    if (std::search(data.begin(), data.end(), artifact.value.begin(), artifact.value.end()) != data.end())
      throw Error("artificial secret appeared in public bytes: " + artifact.label);
  }
}
std::pair<std::size_t, std::uintmax_t> history(const std::filesystem::path& db) {
  std::size_t records = 0;
  std::uintmax_t size = 0;
  for (const auto& entry : std::filesystem::directory_iterator(db)) {
    if (entry.path().filename().string().starts_with("r-")) {
      require(entry.is_regular_file(), "artificial history is not regular");
      ++records;
      size += entry.file_size();
    }
  }
  return {records, size};
}
template<class Function> double milliseconds(Function function) {
  auto begin = Clock::now();
  function();
  return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
}
void numbers(const std::vector<double>& values) {
  std::cout << '[';
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i) std::cout << ',';
    std::cout << values[i];
  }
  std::cout << ']';
}
void leakcheck() {
  TemporaryDirectory temporary;
  Paths paths{temporary.path / "db", temporary.path / "secret"};
  LocalSecretStore::initialize(paths);
  LocalSecretStore store(paths);
  AuthService auth(store);
  const std::string user = "artificial_resource";
  auto password = bytes(password_marker);
  auto suffix = bytes(std::string_view("password\0\xffsynthetic", 19));
  password.insert(password.end(), suffix.begin(), suffix.end());
  auto factor_bytes = bytes("ARTIFICIAL-FACTOR-TEST-ONLY:exact bytes");
  factor_bytes.push_back(0);
  factor_bytes.push_back(255);
  auto factor_path = temporary.path / "factor";
  {
    std::ofstream output(factor_path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(factor_bytes.data()), static_cast<std::streamsize>(factor_bytes.size()));
    require(bool(output), "cannot write artificial factor");
  }
  auto factor = file_digest(factor_path);
  require(auth.register_user(user, password, factor).version == 1, "artificial registration failed");
  std::vector<Artifact> artifacts;
  add_artifact(artifacts, "password", password);
  add_artifact(artifacts, "factor bytes", factor_bytes);
  add_artifact(artifacts, "factor digest", factor);
  auto f = fingerprint(user, password, factor);
  add_artifact(artifacts, "fingerprint", f);
  auto capture_state = [&] {
    auto transaction = store.transaction();
    auto state = transaction->load_user(user);
    require(state.has_value(), "artificial state disappeared");
    add_artifact(artifacts, "root key", transaction->root_key().value);
    add_artifact(artifacts, "seed", state->seed.value);
    auto pepper = derive(transaction->root_key(), "pepper", user);
    add_artifact(artifacts, "pepper", pepper.value);
    auto vector_bytes = encode_vector(embedding(state->seed, f, state->version));
    add_artifact(artifacts, "serialized vector", vector_bytes);
  };
  capture_state();
  std::vector<double> login_ms;
  std::vector<std::pair<std::size_t, std::uintmax_t>> history_sizes{history(paths.db)};
  for (int i = 0; i < 3; ++i) {
    login_ms.push_back(milliseconds([&] {
      require(auth.authenticate_and_advance(user, password, factor) == LoginResult::advanced, "artificial login failed");
    }));
    require(auth.status(user).version == std::uint64_t(i + 2), "artificial login did not advance");
    capture_state();
    history_sizes.push_back(history(paths.db));
  }
  auth.backup(temporary.path / "backup", temporary.path / "recovery-key");
  std::size_t public_files = 0;
  for (const auto& entry : std::filesystem::directory_iterator(paths.db)) {
    require(entry.is_regular_file(), "artificial public entry is not regular");
    check_artifacts(bytes(entry.path().filename().string()), artifacts);
    check_artifacts(read_file(entry.path()), artifacts);
    ++public_files;
  }
  check_artifacts(read_file(temporary.path / "backup"), artifacts);
  // Both comparisons execute the same real Argon2id parameters and the same
  // artificial input. A successful login itself performs TWO verifier calls.
  Key root, seed;
  for (std::size_t i = 0; i < 32; ++i) {
    root.value[i] = Byte(i + 17);
    seed.value[i] = Byte(i + 93);
  }
  Salt salt{};
  std::fill(salt.begin(), salt.end(), Byte(173));
  std::vector<double> baseline_ms, embedding_ms;
  for (int i = 0; i < 3; ++i) {
    for (bool embedded : {false, true}) {
      double elapsed = milliseconds([&] {
        auto result = verifier(root, seed, user, password, factor, 4, salt, embedded);
        erase(result.data(), result.size());
      });
      (embedded ? embedding_ms : baseline_ms).push_back(elapsed);
    }
  }
  rusage usage{};
  require(::getrusage(RUSAGE_SELF, &usage) == 0, "cannot measure artificial test RSS");
  require(history_sizes.front().first == 1 && history_sizes.back().first == 4, "unexpected artificial history growth");
  std::cout << std::setprecision(9)
            << "{\"schema\":1,\"synthetic_only\":true,\"public_scan_passed\":true,\"public_files_scanned\":" << public_files
            << ",\"backup_scanned\":true,\"successful_logins\":3,\"login_ms\":";
  numbers(login_ms);
  std::cout << ",\"baseline_verifier_ms\":";
  numbers(baseline_ms);
  std::cout << ",\"embedding_verifier_ms\":";
  numbers(embedding_ms);
  std::cout << ",\"peak_rss_kib\":" << usage.ru_maxrss
            << ",\"argon_memory_kib\":65536,\"argon_passes\":3,\"argon_lanes\":1,\"history\":[";
  for (std::size_t i = 0; i < history_sizes.size(); ++i) {
    if (i) std::cout << ',';
    std::cout << "{\"records\":" << history_sizes[i].first << ",\"bytes\":" << history_sizes[i].second << '}';
  }
  std::cout << "]}\n";
}
}
int main(int argc, char** argv) {
  try {
    require(argc == 2, "usage: test_auth_reference_probe fixtures|leakcheck");
    initialize_crypto();
    std::string_view mode = argv[1];
    if (mode == "fixtures") fixtures();
    else if (mode == "leakcheck") leakcheck();
    else throw Error("unknown artificial probe mode");
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
