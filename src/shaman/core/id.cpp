#include "shaman/core/id.hpp"

#include <chrono>
#include <format>
#include <random>

namespace shaman {

int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// Time prefix keeps ids sortable; 64 bits from the OS CSPRNG make them unguessable (permission and
// session ids are capabilities on the HTTP API).
std::string make_id(std::string_view prefix) {
  static thread_local std::random_device rd;
  uint64_t r = (uint64_t(rd()) << 32) | rd();
  return std::format("{}_{:012x}{:016x}", prefix, now_ms(), r);
}

}  // namespace shaman
