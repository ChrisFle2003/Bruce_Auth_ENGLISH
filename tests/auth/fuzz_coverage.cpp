// GCC trace-pc callback. This translation unit MUST NOT be coverage-instrumented.
#include <array>
#include <cstddef>
#include <cstdint>
namespace {
std::array<unsigned char,65536> seen{};
bool enabled=false;
std::size_t total=0, novelty=0;
}
extern "C" void __sanitizer_cov_trace_pc() {
  if (!enabled) return;
  const auto pc=reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  const auto slot=((pc>>4)^(pc>>20))&(seen.size()-1);
  if (!seen[slot]) { seen[slot]=1; ++total; ++novelty; }
}
extern "C" void bruce_fuzz_begin() { novelty=0; enabled=true; }
extern "C" std::size_t bruce_fuzz_end() { enabled=false; return novelty; }
extern "C" std::size_t bruce_fuzz_coverage() { return total; }
