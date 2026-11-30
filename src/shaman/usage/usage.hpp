#pragma once

#include <chrono>
#include <filesystem>
#include <string>

#include "shaman/core/json.hpp"
#include "shaman/llm/message.hpp"

namespace shaman::usage {

// Per-model request/token budgets. 0 disables that check. Values are the
// provider's published free-tier (or paid-plan) limits for one model.
struct Limits {
  int rpm = 0;
  int rpd = 0;
  int tpm = 0;
  int tpd = 0;
  bool any() const { return rpm || rpd || tpm || tpd; }
};

struct Check {
  bool allowed = true;
  int wait_s = 0;      // seconds until the blocking window frees up
  std::string reason;  // human-readable when !allowed
};

struct Report {
  int64_t minute_requests = 0;
  int64_t minute_tokens = 0;
  int64_t day_requests = 0;
  int64_t day_tokens = 0;
};

// Small, file-backed sliding-window counter shared by all shaman processes
// using the same data directory. File locking makes concurrent CLIs safe.
class Tracker {
 public:
  explicit Tracker(std::filesystem::path file);

  // Reserve one request if the limits allow it. Call before each HTTP attempt.
  Check check(const std::string& key, const Limits& limits, int64_t estimated_tokens);
  // Add the tokens a successful response actually used.
  void record(const std::string& key, const llm::Usage& usage);
  Report report(const std::string& key);

 private:
  std::filesystem::path file_;
};

}  // namespace shaman::usage
