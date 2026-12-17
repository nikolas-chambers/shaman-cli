#include "shaman/http/http.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <mutex>

#include "shaman/core/log.hpp"
#include "shaman/core/strings.hpp"

namespace shaman::http {
namespace {

void global_init() {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

struct Ctx {
  CURL* curl;
  const Request* req;
  const std::function<bool(std::string_view)>* on_data;
  Response* res;
  bool aborted = false;
};

size_t on_write(char* ptr, size_t size, size_t n, void* user) {
  auto* ctx = static_cast<Ctx*>(user);
  size_t len = size * n;
  long status = 0;
  curl_easy_getinfo(ctx->curl, CURLINFO_RESPONSE_CODE, &status);
  if (status >= 300 || !ctx->on_data) {
    if (ctx->res->body.size() + len > 512u * 1024u * 1024u) {
      ctx->aborted = true;
      return 0;
    }
    ctx->res->body.append(ptr, len);
    return len;
  }
  if (!(*ctx->on_data)(std::string_view(ptr, len))) {
    ctx->aborted = true;
    return 0;
  }
  return len;
}

size_t on_header(char* ptr, size_t size, size_t n, void* user) {
  auto* res = static_cast<Response*>(user);
  std::string_view line(ptr, size * n);
  auto colon = line.find(':');
  if (colon != std::string_view::npos) {
    std::string name(line.substr(0, colon));
    for (auto& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    auto value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n')) value.remove_suffix(1);
    res->headers.emplace_back(std::move(name), std::string(value));
  }
  return size * n;
}

int on_progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  auto* ctx = static_cast<Ctx*>(user);
  return ctx->req->cancel && ctx->req->cancel->load() ? 1 : 0;
}

Result<Response> perform(const Request& req, const std::function<bool(std::string_view)>* on_data) {
  global_init();
  CURL* curl = curl_easy_init();
  if (!curl) return fail("curl init failed");
  Response res;
  Ctx ctx{curl, &req, on_data, &res};

  curl_slist* headers = nullptr;
  for (auto& [k, v] : req.headers) headers = curl_slist_append(headers, (k + ": " + v).c_str());
  curl_easy_setopt(curl, CURLOPT_URL, req.url.c_str());
  curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, req.method.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  if (!req.body.empty() || req.method == "POST") {
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, long(req.body.size()));
  }
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, req.timeout_s);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "shaman-cli/0.1");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_write);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, on_header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &res);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
  // libcurl ignores the curl CLI's CA env vars; honour them for proxies and corporate CAs.
  for (const char* var : {"SHAMAN_CA_BUNDLE", "CURL_CA_BUNDLE", "SSL_CERT_FILE"})
    if (const char* ca = std::getenv(var); ca && *ca) {
      curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
      break;
    }

  auto t0 = std::chrono::steady_clock::now();
  log::debug(log::Cat::http, "{} {} ({} bytes)", req.method, req.url, req.body.size());
  CURLcode rc = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  log::debug(log::Cat::http, "{} {} -> {} in {}ms", req.method, req.url, res.status, ms);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);

  if (rc != CURLE_OK && !ctx.aborted) {
    if (req.cancel && req.cancel->load()) return fail("cancelled");
    // Classify by code, not by curl's wording (it changes between versions: "Couldn't" became "Could not").
    Error e{std::string("network error: ") + curl_easy_strerror(rc), 0, true};
    e.unreachable = rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_COULDNT_RESOLVE_PROXY ||
                    rc == CURLE_OPERATION_TIMEDOUT || rc == CURLE_SSL_CONNECT_ERROR || rc == CURLE_RECV_ERROR;
    return std::unexpected(std::move(e));
  }
  return res;
}

}  // namespace

Result<Response> send(const Request& req) { return perform(req, nullptr); }

std::string Response::header(const std::string& name) const {
  for (auto it = headers.rbegin(); it != headers.rend(); ++it)  // last wins (after redirects)
    if (it->first == name) return it->second;
  return "";
}

int Response::retry_after_s() const {
  auto number = [](const std::string& value) -> int {
    auto v = str::parse_int(value);
    if (!v) return 0;
    if (*v < 0) return 0;
    if (*v > 30 * 24 * 3600) return 30 * 24 * 3600;
    return int(*v);
  };
  if (auto v = header("retry-after"); !v.empty())
    if (int n = number(v); n > 0) return n;
  if (auto v = header("x-ratelimit-reset-after"); !v.empty())
    if (int n = number(v); n > 0) return n;
  if (auto v = header("x-ratelimit-reset"); !v.empty()) {  // epoch seconds
    if (auto at = str::parse_int(v); at && *at > 0) {
      auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
      long long diff = *at - now;
      if (diff < 0) return 0;
      if (diff > 30 * 24 * 3600) return 30 * 24 * 3600;
      return int(diff);
    }
  }
  return 0;
}

std::string form(const std::vector<std::pair<std::string, std::string>>& fields) {
  std::string out;
  for (auto& [k, v] : fields) {
    if (!out.empty()) out += '&';
    out += str::url_encode(k) + "=" + str::url_encode(v);
  }
  return out;
}

Result<Response> stream(const Request& req, const std::function<bool(std::string_view)>& on_data) {
  return perform(req, &on_data);
}

}  // namespace shaman::http
