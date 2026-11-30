#include "shaman/provider/budget.hpp"

#include <algorithm>

#include "shaman/http/http.hpp"

namespace shaman::provider {

std::optional<double> remaining_credits(const Endpoint& endpoint) {
  if (endpoint.credit_url.empty()) return std::nullopt;
  http::Request req;
  req.method = "GET";
  req.url = endpoint.credit_url;
  req.timeout_s = 10;
  for (auto& [k, v] : endpoint.headers) req.headers.emplace_back(k, v);
  if (!endpoint.api_key.empty()) {
    if (endpoint.auth_header.empty()) req.headers.emplace_back("Authorization", "Bearer " + endpoint.api_key);
    else req.headers.emplace_back(endpoint.auth_header, endpoint.api_key);
  }
  auto res = http::send(req);
  if (!res || res->status != 200) return std::nullopt;
  try {
    auto j = Json::parse(res->body);
    auto d = j.value("data", Json::object());
    std::optional<double> best;
    auto take = [&](double v) {
      if (v > 0) best = best ? std::min(*best, v) : v;
    };
    if (d["limit_remaining"].is_number()) take(d["limit_remaining"].get<double>());
    if (auto b = d.find("effective_budget"); b != d.end() && b->is_object() && (*b)["remaining_usd"].is_number())
      take((*b)["remaining_usd"].get<double>());
    if (d["total_credits"].is_number() && d["total_usage"].is_number())
      take(d["total_credits"].get<double>() - d["total_usage"].get<double>());
    return best;
  } catch (...) {
    return std::nullopt;
  }
}

}  // namespace shaman::provider
