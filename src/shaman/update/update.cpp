#include "shaman/update/update.hpp"

#include "shaman/core/paths.hpp"
#include "shaman/core/process.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>

#include "shaman/core/json.hpp"
#include "shaman/http/http.hpp"
#include "shaman/version.hpp"

#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>  // SHA-256 from the system, no OpenSSL needed
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/sha.h>
#endif

#include <algorithm>
#include <cctype>
#include <sstream>

namespace shaman::update {
namespace fs = std::filesystem;

std::string asset_name() {
  if (process::termux()) return "shaman-android-termux-aarch64";  // built against Termux's own libraries
#if defined(_WIN32)
  std::string os = "windows";
#elif defined(__APPLE__)
  std::string os = "macos";
#else
  std::string os = "linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
  std::string arch = "arm64";
#else
  std::string arch = "x64";
#endif
  return "shaman-" + os + "-" + arch
#ifdef _WIN32
         + ".exe"
#endif
      ;
}

std::string sha256_hex(std::string_view data) {
  unsigned char digest[32];
#ifdef _WIN32
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
  BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
  BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()), 0);
  BCryptFinishHash(hash, digest, sizeof digest, 0);
  BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(alg, 0);
#elif defined(__APPLE__)
  CC_SHA256(data.data(), static_cast<CC_LONG>(data.size()), digest);
#else
  SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), digest);
#endif
  static constexpr char hex[] = "0123456789abcdef";
  std::string out;
  for (unsigned char b : digest) out += hex[b >> 4], out += hex[b & 15];
  return out;
}

std::string checksum_for_asset(std::string_view sums, std::string_view asset) {
  std::istringstream in{std::string(sums)};
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream fields(line);
    std::string hash, name;
    if (!(fields >> hash >> name)) continue;
    if (!name.empty() && name.front() == '*') name.erase(name.begin());
    if (name == asset) {
      std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      return hash;
    }
  }
  return "";
}

static bool valid_sha256(std::string_view s) {
  return s.size() == 64 && std::ranges::all_of(s, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); });
}

static int compare_versions(const std::string& a, const std::string& b) {
  auto parse = [](std::string s) {
    if (!s.empty() && s[0] == 'v') s.erase(0, 1);
    std::vector<int> v;
    size_t pos = 0;
    while (pos < s.size()) {
      v.push_back(std::atoi(s.c_str() + pos));
      pos = s.find('.', pos);
      if (pos == std::string::npos) break;
      ++pos;
    }
    return v;
  };
  auto va = parse(a), vb = parse(b);
  return va < vb ? -1 : va > vb ? 1 : 0;
}

std::optional<std::string> newer_version(bool enabled) {
  const char* off = std::getenv("SHAMAN_NO_UPDATE_CHECK");
  if (!enabled || (off && *off)) return std::nullopt;
  auto cache = paths::cache_dir() / "update-check.json";
  auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  std::string latest, skip;
  bool known = false;
  try {
    std::ifstream in(cache);
    if (in) {
      auto j = Json::parse(in);
      skip = j.value("skip", "");
      latest = j.value("latest", "");
      known = now - j.value("checked", int64_t(0)) < (latest.empty() ? 3600 : 24 * 3600);  // a failed check is repeated after an hour
    }
  } catch (...) {}
  if (!known) {
    const char* repo_env = std::getenv("SHAMAN_UPDATE_REPO");
    const char* api_env = std::getenv("SHAMAN_UPDATE_API");
    http::Request req;
    req.url = std::format("{}/repos/{}/releases/latest", api_env && *api_env ? api_env : "https://api.github.com",
                          repo_env && *repo_env ? repo_env : "nikolas-chambers/shaman-cli");
    req.headers = {{"Accept", "application/vnd.github+json"}};
    req.timeout_s = 15;
    auto res = http::send(req);
    if (res && res->status == 200) {
      try {
        latest = Json::parse(res->body).value("tag_name", "");
      } catch (...) {}
    }
    std::error_code ec;
    fs::create_directories(cache.parent_path(), ec);
    std::ofstream(cache) << Json{{"checked", now}, {"latest", latest}, {"skip", skip}}.dump();  // offline keeps what was known
  }
  if (latest.empty() || latest == skip || compare_versions(latest, kVersion) <= 0) return std::nullopt;
  return latest;
}

int upgrade(const std::string& version, bool check_only, std::ostream& out, std::ostream& err) {
  const char* repo_env = std::getenv("SHAMAN_UPDATE_REPO");
  std::string repo = repo_env && *repo_env ? repo_env : "nikolas-chambers/shaman-cli";
  const char* api_env = std::getenv("SHAMAN_UPDATE_API");  // test hook
  std::string api = api_env && *api_env ? api_env : "https://api.github.com";
  http::Request req;
  req.url = version.empty() ? std::format("{}/repos/{}/releases/latest", api, repo)
                            : std::format("{}/repos/{}/releases/tags/{}", api, repo, version.starts_with("v") ? version : "v" + version);
  req.headers = {{"Accept", "application/vnd.github+json"}};
  auto res = http::send(req);
  if (!res) return err << "upgrade: " << res.error().message << "\n", 1;
  if (res->status != 200) return err << "upgrade: no release found (HTTP " << res->status << ")\n", 1;
  Json rel;
  try {
    rel = Json::parse(res->body);
  } catch (...) {
    return err << "upgrade: unreadable release data from " << api << "\n", 1;
  }
  std::string tag = rel.value("tag_name", "");
  if (version.empty() && compare_versions(tag, kVersion) <= 0) return out << "shaman " << kVersion << " is up to date\n", 0;
  if (check_only) return out << "shaman " << tag << " is available (you have " << kVersion << "). Run `shaman upgrade`.\n", 0;

  std::string url, digest, sums_url;
  for (auto& a : rel.value("assets", Json::array())) {
    auto aname = a.value("name", "");
    if (aname == asset_name()) {
      url = a.value("browser_download_url", "");
      digest = a.value("digest", "");
    } else if (aname == "SHA256SUMS") {
      sums_url = a.value("browser_download_url", "");
    }
  }
  if (url.empty()) return err << "upgrade: release " << tag << " has no " << asset_name() << "\n", 1;
  std::string expected;
  if (!digest.empty()) {
    auto value = digest.starts_with("sha256:") ? digest.substr(7) : digest;
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (!valid_sha256(value)) return err << "upgrade: malformed digest for " << asset_name() << "\n", 1;
    expected = value;
  }
  const char* allow_env = std::getenv("SHAMAN_ALLOW_UNVERIFIED_UPDATE");
  bool allow_unverified = allow_env && *allow_env && std::string(allow_env) != "0";

  auto self = paths::executable();  // portable installs keep shaman.ini and data/ beside it, untouched
  if (self.empty()) return err << "upgrade: cannot locate the running binary\n", 1;
  auto tmp = self;
  tmp += ".new";
  out << "Downloading " << tag << "...\n";
  auto dl = http::send({.url = url, .timeout_s = 600});
  if (!dl || dl->status != 200 || dl->body.size() < 100'000) return err << "upgrade: download failed\n", 1;
  if (expected.empty() && !sums_url.empty()) {
    if (auto sums = http::send({.url = sums_url, .timeout_s = 30}); sums && sums->status == 200)
      expected = checksum_for_asset(sums->body, asset_name());
  }
  auto actual = sha256_hex(dl->body);
  if (!expected.empty()) {
    if (actual != expected) return err << "upgrade: checksum mismatch for " << asset_name() << " (expected " << expected << ", got " << actual << ")\n", 1;
    out << "verified sha256 " << actual.substr(0, 12) << "...\n";
  } else if (allow_unverified) {
    out << "warning: no checksum available; continuing unverified because SHAMAN_ALLOW_UNVERIFIED_UPDATE is set\n";
  } else {
    return err << "upgrade: release has no checksum for " << asset_name() << "; refusing unverified update (set SHAMAN_ALLOW_UNVERIFIED_UPDATE=1 to override)\n", 1;
  }
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << dl->body;
    if (!out) return err << "upgrade: cannot write " << tmp.string() << " (try with sudo)\n", 1;
  }
  std::error_code ec;
  fs::permissions(tmp, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                           fs::perms::others_exec, ec);
#ifdef _WIN32
  auto old = self;
  old += ".old";
  fs::rename(self, old, ec);  // Windows can't overwrite a running exe, but can rename it
#endif
  fs::rename(tmp, self, ec);
  if (ec) {
#ifdef _WIN32
    std::error_code back;
    fs::rename(old, self, back);  // put the running binary back rather than leave no shaman at all
#endif
    return err << "upgrade: cannot replace " << self.string() << ": " << ec.message() << "\n", 1;
  }
  out << "Upgraded to " << tag << "\n";
  return 0;
}

void skip_version(const std::string& tag) {
  auto cache = paths::cache_dir() / "update-check.json";
  Json j = Json::object();
  try {
    std::ifstream in(cache);
    if (in) j = Json::parse(in);
  } catch (...) {}
  j["skip"] = tag;
  std::error_code ec;
  fs::create_directories(cache.parent_path(), ec);
  std::ofstream(cache) << j.dump();
}

}  // namespace shaman::update
