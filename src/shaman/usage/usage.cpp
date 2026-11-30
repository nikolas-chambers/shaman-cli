#include "shaman/usage/usage.hpp"

#include <algorithm>
#include <fstream>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace shaman::usage {
namespace fs = std::filesystem;
using Clock = std::chrono::system_clock;
using Sec = std::chrono::seconds;

namespace {

#ifndef _WIN32
struct Lock {
  explicit Lock(const fs::path& p) {
    fd_ = ::open(p.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd_ >= 0) ::flock(fd_, LOCK_EX);
  }
  ~Lock() {
    if (fd_ >= 0) {
      ::flock(fd_, LOCK_UN);
      ::close(fd_);
    }
  }
  int fd_ = -1;
};
#else
struct Lock {
  explicit Lock(const fs::path&) {}
};
#endif

std::string today() { return std::format("{:%Y-%m-%d}", std::chrono::floor<std::chrono::days>(Clock::now())); }

int64_t now_s() { return std::chrono::duration_cast<Sec>(Clock::now().time_since_epoch()).count(); }

int seconds_until_midnight() {
  auto now = Clock::now();
  auto tomorrow = std::chrono::floor<std::chrono::days>(now) + std::chrono::days{1};
  return int(std::chrono::duration_cast<Sec>(tomorrow - now).count());
}

Json load(const fs::path& file) {
  std::ifstream in(file);
  if (!in) return Json::object();
  try {
    Json j;
    in >> j;
    return j.is_object() ? j : Json::object();
  } catch (...) {
    return Json::object();  // a corrupt counter file must never break a turn
  }
}

void save(const fs::path& file, const Json& root) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::trunc);
  if (out) out << root.dump(2) << '\n';
}

}  // namespace

Tracker::Tracker(fs::path file) : file_(std::move(file)) {}

Check Tracker::check(const std::string& key, const Limits& limits, int64_t estimated_tokens) {
  Check result;
  if (!limits.any() || key.empty()) return result;

  Lock lock(file_.string() + ".lock");
  Json root = load(file_);
  Json keys = root.value("keys", Json::object());
  Json entry = keys.value(key, Json::object());
  if (entry.value("day", "") != today()) {
    entry["day"] = today();
    entry["day_requests"] = 0;
    entry["day_tokens"] = 0;
  }
  int64_t now = now_s();

  std::vector<int64_t> requests;
  for (auto& v : entry.value("requests", Json::array()))
    if (v.is_number_integer() && now - v.get<int64_t>() < 60) requests.push_back(v.get<int64_t>());
  std::vector<std::pair<int64_t, int64_t>> tokens;
  for (auto& v : entry.value("tokens", Json::array())) {
    if (!v.is_array() || v.size() != 2 || !v[0].is_number_integer() || !v[1].is_number_integer()) continue;
    if (now - v[0].get<int64_t>() < 60) tokens.emplace_back(v[0].get<int64_t>(), v[1].get<int64_t>());
  }
  int64_t day_requests = entry.value("day_requests", int64_t(0));
  int64_t day_tokens = entry.value("day_tokens", int64_t(0));

  auto blocked = [&](std::string reason, int wait) {
    result.allowed = false;
    result.reason = std::move(reason);
    result.wait_s = std::max(1, wait);
  };

  if (limits.rpm > 0 && int(requests.size()) >= limits.rpm)
    blocked(std::format("RPM limit ({}) reached for {}", limits.rpm, key), 60 - int(now - requests.front()));
  if (result.allowed && limits.rpd > 0 && day_requests >= limits.rpd)
    blocked(std::format("RPD limit ({}) reached for {}", limits.rpd, key), seconds_until_midnight());

  if (result.allowed && limits.tpm > 0) {
    int64_t sum = 0;
    for (auto& [_, n] : tokens) sum += n;
    int wait = 0;
    while (!tokens.empty() && sum + estimated_tokens > limits.tpm) {
      auto [at, n] = tokens.front();
      tokens.erase(tokens.begin());
      sum -= n;
      wait = std::max(1, 60 - int(now - at));
    }
    if (sum + estimated_tokens > limits.tpm)
      blocked(std::format("TPM limit ({}) reached for {}", limits.tpm, key), wait ? wait : 60);
  }
  if (result.allowed && limits.tpd > 0 && day_tokens + estimated_tokens > limits.tpd)
    blocked(std::format("TPD limit ({}) reached for {}", limits.tpd, key), seconds_until_midnight());

  if (!result.allowed) return result;

  requests.push_back(now);
  entry["requests"] = Json::array();
  for (auto t : requests) entry["requests"].push_back(t);
  entry["day_requests"] = day_requests + 1;
  keys[key] = entry;
  root["keys"] = keys;
  save(file_, root);
  return result;
}

void Tracker::record(const std::string& key, const llm::Usage& usage) {
  if (key.empty()) return;
  Lock lock(file_.string() + ".lock");
  Json root = load(file_);
  Json keys = root.value("keys", Json::object());
  Json entry = keys.value(key, Json::object());
  if (entry.value("day", "") != today()) {
    entry["day"] = today();
    entry["day_requests"] = 0;
    entry["day_tokens"] = 0;
  }
  Json tokens = entry.value("tokens", Json::array());
  tokens.push_back(Json::array({now_s(), usage.total()}));
  entry["tokens"] = tokens;
  entry["day_tokens"] = entry.value("day_tokens", int64_t(0)) + usage.total();
  keys[key] = entry;
  root["keys"] = keys;
  save(file_, root);
}

Report Tracker::report(const std::string& key) {
  Report r;
  if (key.empty()) return r;
  Lock lock(file_.string() + ".lock");
  Json root = load(file_);
  Json entry = root.value("keys", Json::object()).value(key, Json::object());
  if (entry.value("day", "") != today()) return r;
  int64_t now = now_s();
  for (auto& v : entry.value("requests", Json::array()))
    if (v.is_number_integer() && now - v.get<int64_t>() < 60) ++r.minute_requests;
  for (auto& v : entry.value("tokens", Json::array())) {
    if (!v.is_array() || v.size() != 2 || !v[0].is_number_integer() || !v[1].is_number_integer()) continue;
    if (now - v[0].get<int64_t>() < 60) r.minute_tokens += v[1].get<int64_t>();
  }
  r.day_requests = entry.value("day_requests", int64_t(0));
  r.day_tokens = entry.value("day_tokens", int64_t(0));
  return r;
}

}  // namespace shaman::usage
