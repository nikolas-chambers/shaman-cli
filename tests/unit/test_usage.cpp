#include "test.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>

#include "shaman/http/http.hpp"
#include "shaman/usage/usage.hpp"

namespace fs = std::filesystem;

TEST(usage_rpm_sliding_window) {
  auto file = fs::temp_directory_path() / ("shaman-usage-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
  std::error_code ec;
  fs::remove(file, ec);
  fs::remove(fs::path(file.string() + ".lock"), ec);
  shaman::usage::Tracker a(file), b(file);  // two processes share the same counters
  shaman::usage::Limits l;
  l.rpm = 2;
  CHECK(a.check("groq/openai/gpt-oss-20b", l, 100).allowed);
  CHECK(a.check("groq/openai/gpt-oss-20b", l, 100).allowed);
  auto third = b.check("groq/openai/gpt-oss-20b", l, 100);
  CHECK(!third.allowed);
  CHECK(third.wait_s > 0);
  CHECK(a.check("other/model", l, 100).allowed);  // limits are per model
  fs::remove(file, ec);
  fs::remove(fs::path(file.string() + ".lock"), ec);
}

TEST(usage_day_token_budget) {
  auto file = fs::temp_directory_path() / ("shaman-usage-day-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
  std::error_code ec;
  shaman::usage::Tracker t(file);
  shaman::usage::Limits l;
  l.tpd = 100;
  CHECK(t.check("x/y", l, 10).allowed);
  shaman::llm::Usage u;
  u.input = 60;
  u.output = 40;
  t.record("x/y", u);
  auto report = t.report("x/y");
  CHECK_EQ(report.day_requests, int64_t(1));
  CHECK_EQ(report.day_tokens, int64_t(100));
  auto next = t.check("x/y", l, 10);
  CHECK(!next.allowed);
  CHECK(next.reason.find("TPD") != std::string::npos);
  fs::remove(file, ec);
  fs::remove(fs::path(file.string() + ".lock"), ec);
}

TEST(http_retry_after_headers) {
  shaman::http::Response r;
  r.headers = {{"retry-after", "7"}, {"x-ratelimit-reset-after", "9"}};
  CHECK_EQ(r.retry_after_s(), 7);
  r.headers = {{"x-ratelimit-reset-after", "9"}};
  CHECK_EQ(r.retry_after_s(), 9);
  r.headers = {{"retry-after", "not-a-number"}};
  CHECK_EQ(r.retry_after_s(), 0);
}
