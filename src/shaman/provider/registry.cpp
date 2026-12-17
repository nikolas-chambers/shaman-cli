#include "shaman/provider/registry.hpp"

#include <cstdlib>

#include "shaman/core/log.hpp"
#include "shaman/core/process.hpp"
#include "shaman/core/strings.hpp"
#include "shaman/provider/catalog.hpp"

namespace shaman::embedded {
extern const std::string_view tuned_json;  // generated from tuned.json
}

namespace shaman::provider {

static usage::Limits limits_from(const Json& v, usage::Limits base) {
  if (!v.is_object()) return base;
  base.rpm = v.value("rpm", base.rpm);
  base.rpd = v.value("rpd", base.rpd);
  base.tpm = v.value("tpm", base.tpm);
  base.tpd = v.value("tpd", base.tpd);
  return base;
}

// Apply one model spec ({name, context, output, cost, vision, ...}) onto
// `info`, in place. Shared by user config and plugin model enrichments so
// both speak identical field semantics. Only fields present are touched.
static void apply_model_spec(ModelInfo& info, const Json& m) {
  if (!m.is_object()) return;
  if (auto v = m.find("name"); v != m.end() && v->is_string()) info.name = *v;
  if (auto c = m.find("context"); c != m.end()) {  // a number is the window; an object holds tweaks
    if (c->is_number() && c->get<int64_t>() > 0) info.context = c->get<int64_t>();
    else if (c->is_object()) {
      info.context_options = *c;
      if (auto w = c->find("window"); w != c->end() && w->is_number() && w->get<int64_t>() > 0) info.context = w->get<int64_t>();
    }
  }
  if (auto v = m.find("output"); v != m.end() && v->is_number() && v->get<int64_t>() > 0) info.output = v->get<int64_t>();
  if (auto v = m.find("timeout"); v != m.end() && v->is_number()) info.timeout_s = v->get<int>();
  if (auto v = m.find("vision"); v != m.end() && v->is_boolean()) info.vision = *v;
  if (auto v = m.find("free"); v != m.end() && v->is_boolean()) info.is_free = *v;
  if (auto cost = m.find("cost"); cost != m.end() && cost->is_object()) {
    if (auto v = cost->find("input"); v != cost->end() && v->is_number() && v->get<double>() >= 0) info.cost_input = v->get<double>();
    if (auto v = cost->find("output"); v != cost->end() && v->is_number() && v->get<double>() >= 0) info.cost_output = v->get<double>();
    for (auto k : {"cacheRead", "cache_read"})
      if (auto v = cost->find(k); v != cost->end() && v->is_number() && v->get<double>() >= 0) info.cost_cache_read = v->get<double>();
  }
  for (auto k : {"supportsTemperature", "supports_temperature"})
    if (auto v = m.find(k); v != m.end() && v->is_boolean()) info.supports_temperature = *v;
  for (auto k : {"supportsReasoning", "supports_reasoning"})
    if (auto v = m.find(k); v != m.end() && v->is_boolean()) info.supports_reasoning = *v;
  for (auto k : {"structuredOutput", "supportsStructuredOutput", "supports_structured_output"})
    if (auto v = m.find(k); v != m.end() && v->is_boolean()) info.supports_structured_output = *v;
  if (auto v = m.find("api"); v != m.end() && v->is_string())
    if (auto api = parse_api(v->get<std::string>())) info.api = *api;
  if (auto v = m.find("temperature"); v != m.end() && v->is_number()) info.temperature = v->get<double>();
  for (auto k : {"reasoningEffort", "reasoning_effort"})
    if (auto v = m.find(k); v != m.end() && v->is_string()) info.reasoning_effort = *v;
  if (auto b = m.find("body"); b != m.end() && b->is_object()) info.body = *b;
  if (auto t = m.find("tools"); t != m.end() && t->is_object()) info.tools = *t;
  info.limits = limits_from(m.value("limits", Json::object()), info.limits);
  if (auto f = m.find("responseFormat"); f != m.end() && f->is_object()) info.response_format = *f;
  if (auto v = m.find("toolChoice"); v != m.end() && v->is_string()) info.tool_choice = *v;
  if (auto v = m.find("maxTokens"); v != m.end() && v->is_number_integer() && v->get<int64_t>() > 0) info.max_tokens = v->get<int64_t>();
}

Registry::Registry(const Config& config, const auth::Store& auth, const Json& model_enrichments)
    : config_(config), auth_(auth), providers_(builtin()) {
  apply_model_enrichments(model_enrichments);
  apply_tuned(Json::parse(embedded::tuned_json, nullptr, false));  // over plugins, under user config
  apply_config(config.provider);
}

// Models tuned for shaman, best first: their settings, then their rank.
void Registry::apply_tuned(const Json& tuned) {
  if (!tuned.is_array()) return;
  apply_model_enrichments(tuned);
  int rank = 0;
  for (auto& e : tuned)
    for (auto& p : providers_)
      if (e.is_object() && p.id == e.value("provider", ""))
        for (auto& m : p.models)
          if (m.id == e.value("id", "")) m.tuned = ++rank;
}

// provider.<id>: { name, api, baseURL, apiKey, env, headers, models: { id: { name, context, output, cost, vision } } }
void Registry::apply_config(const Json& providers) {
  for (auto& [id, spec] : providers.items()) {
    if (!spec.is_object()) continue;
    ProviderInfo* p = nullptr;
    for (auto& existing : providers_)
      if (existing.id == id) p = &existing;
    if (!p) {
      providers_.push_back({});
      p = &providers_.back();
      p->id = id;
      p->name = id;
    }
    auto opts = spec.value("options", Json::object());  // opencode-style nesting is accepted too
    auto get = [&](const char* k) { return spec.contains(k) ? spec[k] : opts.value(k, Json()); };
    if (auto v = get("name"); v.is_string()) p->name = v;
    if (auto v = get("api"); v.is_string())
      if (auto api = parse_api(v.get<std::string>())) p->api = *api;
    if (auto v = get("baseURL"); v.is_string()) p->base_url = v;
    if (auto v = get("apiKey"); v.is_string()) config_keys_[id] = v;
    if (auto v = get("env"); v.is_array()) p->env = v.get<std::vector<std::string>>();
    if (auto v = get("keyless"); v.is_boolean()) p->keyless = v;
    if (auto v = get("headers"); v.is_object())
      for (auto& [h, val] : v.items()) p->headers[h] = val.get<std::string>();
    if (auto v = get("body"); v.is_object()) p->body = v;
    if (auto v = get("authHeader"); v.is_string()) p->auth_header = v;
    if (auto v = get("apiKeyCommand"); v.is_string()) p->key_command = v;
    p->limits = limits_from(get("limits"), p->limits);
    if (auto v = get("responseFormat"); v.is_object()) p->response_format = v;
    if (auto v = get("toolChoice"); v.is_string()) p->tool_choice = v;
    if (auto v = get("maxTokens"); v.is_number_integer()) p->max_tokens = v.get<int64_t>();
    if (auto v = get("creditURL"); v.is_string()) p->credit_url = v;
    auto models = spec.value("models", Json::object());
    for (auto& [mid, m] : models.items()) {
      if (!m.is_object()) continue;
      // Tweak a known model in place (only the fields given), or add a new one.
      auto it = std::ranges::find_if(p->models, [&](const ModelInfo& x) { return x.id == mid; });
      ModelInfo info = it != p->models.end() ? *it : ModelInfo{mid, mid};
      info.limits = p->limits;
      info.response_format = p->response_format;
      info.tool_choice = p->tool_choice;
      info.max_tokens = p->max_tokens;
      apply_model_spec(info, m);
      if (it != p->models.end()) *it = info;
      else p->models.push_back(info);
    }
    log::debug(log::Cat::config, "provider {} configured ({})", id, p->base_url);
  }
}

// Plugin model enrichments: [{provider, id, ...model fields}]. A matching
// known model is tweaked in place; an unknown model on a known provider is
// added; an unknown provider is created only when the entry carries its own
// baseURL (plus optional name/api/env/keyless), so a curated DB cannot invent
// endpoints silently. Runs over builtin() and under apply_config().
void Registry::apply_model_enrichments(const Json& enrichments) {
  if (!enrichments.is_array()) return;
  for (auto& e : enrichments) {
    if (!e.is_object()) continue;
    auto pid = e.value("provider", "");
    auto mid = e.value("id", "");
    if (pid.empty() || mid.empty()) continue;
    ProviderInfo* p = nullptr;
    for (auto& existing : providers_)
      if (existing.id == pid) p = &existing;
    if (!p) {
      auto base = e.value("baseURL", "");
      if (base.empty()) continue;  // unknown provider without an endpoint: skip
      providers_.push_back({});
      p = &providers_.back();
      p->id = pid;
      p->name = e.value("providerName", pid);  // "name" stays the model's name
      if (auto api = parse_api(e.value("api", ""))) p->api = *api;
      p->base_url = base;
      if (auto v = e.find("env"); v != e.end() && v->is_array())
        for (auto& s : *v)
          if (s.is_string()) p->env.push_back(s.get<std::string>());
      if (auto v = e.find("keyless"); v != e.end() && v->is_boolean()) p->keyless = *v;
      p->any_model = true;
    }
    auto it = std::ranges::find_if(p->models, [&](const ModelInfo& x) { return x.id == mid; });
    ModelInfo info = it != p->models.end() ? *it : ModelInfo{mid, mid};
    if (it == p->models.end()) {  // new model inherits provider defaults, like config
      info.limits = p->limits;
      info.response_format = p->response_format;
      info.tool_choice = p->tool_choice;
      info.max_tokens = p->max_tokens;
    }
    apply_model_spec(info, e);
    if (it != p->models.end()) *it = info;
    else p->models.push_back(info);
    log::debug(log::Cat::provider, "plugin enriched model {}/{} (ctx {} out {})", pid, mid, info.context, info.output);
  }
}

const ProviderInfo* Registry::find(const std::string& id) const {
  for (auto& p : providers_)
    if (p.id == id) return &p;
  return nullptr;
}

KeyInfo Registry::key(const ProviderInfo& p) const {
  if (auto it = config_keys_.find(p.id); it != config_keys_.end() && !it->second.empty()) return {it->second, "config"};
  if (auto k = auth_.key(p.id)) return {*k, auth_.in_keychain(p.id) ? "keychain" : "auth"};
  for (auto& var : p.env)
    if (const char* v = std::getenv(var.c_str()); v && *v) return {v, "env " + var};
  if (!p.key_command.empty()) {
    std::lock_guard lock(command_mu_);
    auto& cached = command_keys_[p.id];
    if (cached.key.empty() || std::chrono::steady_clock::now() - cached.at > std::chrono::minutes(45)) {
      auto r = process::shell(p.key_command, {.timeout = std::chrono::seconds(30)});
      if (r && r->exit_code == 0 && !str::trim(r->output).empty()) cached = {str::trim(r->output), std::chrono::steady_clock::now()};
      else log::debug(log::Cat::provider, "{} apiKeyCommand failed: {}", p.id, r ? r->output.substr(0, 200) : r.error().message);
    }
    if (!cached.key.empty()) return {cached.key, "command"};
  }
  if (p.keyless) return {"", "none (local)"};
  return {"", ""};
}

bool Registry::usable(const ProviderInfo& p) const { return !key(p).source.empty(); }

std::vector<ModelInfo> Registry::visible_models(const ProviderInfo& p) const {
  if (!config_.tuned_only) return p.models;
  std::vector<ModelInfo> out;
  for (auto& m : p.models)
    if (m.tuned) out.push_back(m);
  std::ranges::sort(out, {}, &ModelInfo::tuned);
  return out;
}

std::optional<std::string> Registry::best_tuned(std::string_view except) const {
  std::optional<std::string> best;
  int rank = 0;
  for (auto& p : providers_)
    if (usable(p))
      for (auto& m : p.models)
        if (m.tuned && (!rank || m.tuned < rank) && p.id + "/" + m.id != except) best = p.id + "/" + m.id, rank = m.tuned;
  return best;
}

Result<Resolved> Registry::resolve(std::string_view ref) const {
  std::string pid, mid(ref);
  std::string variant;
  if (auto hash = mid.rfind('#'); hash != std::string::npos) {
    variant = mid.substr(hash + 1);
    mid = mid.substr(0, hash);
  }
  if (auto slash = mid.find('/'); slash != std::string::npos) {
    pid = mid.substr(0, slash);
    mid = mid.substr(slash + 1);  // OpenRouter ids contain slashes themselves: keep the rest intact
  }
  auto build = [&](const ProviderInfo& p, const ModelInfo& m) -> Result<Resolved> {
    auto k = key(p);
    if (k.source.empty())
      return fail(std::format("{} needs an API key: set {} or run `shaman auth login {}`", p.name,
                              p.env.empty() ? "one" : p.env.front(), p.id));
    Endpoint e{p.base_url, k.key, p.auth_header, p.headers, p.credit_url};
    ModelInfo mm = m;
    if (!variant.empty()) mm.reasoning_effort = variant;
    log::debug(log::Cat::provider, "resolved {}/{}{} -> {} (key: {})", p.id, mm.id, variant.empty() ? "" : "#" + variant, e.base_url, k.source);
    return Resolved{p, mm, e, mm.api.value_or(p.api), variant};
  };

  for (auto& p : providers_) {
    if (!pid.empty() && p.id != pid) continue;
    for (auto& m : p.models)  // any known model resolves by name, tuned or not
      if (m.id == mid) return build(p, m);
    if (!pid.empty()) {
      if (p.any_model) {  // unknown id: pass through with defaults
        ModelInfo m{mid, mid};
        // OpenRouter marks free variants with a ":free" suffix; knowing it is free lets
        // a rate-limited run fall back to other free models instead of failing.
        m.is_free = mid.size() > 5 && mid.ends_with(":free");
        return build(p, m);
      }
    }
  }
  return fail("unknown model '" + std::string(ref) + "' (see `shaman models`)");
}

Result<Resolved> Registry::default_model() const {
  if (!config_.model.empty()) return resolve(config_.model);
  if (const char* env = std::getenv("SHAMAN_MODEL"); env && *env) return resolve(env);
  // Prefer the best tuned model, then one that costs nothing, then the first model of the first provider with a key.
  if (config_.tuned_only)
    if (auto t = best_tuned()) return resolve(*t);
  for (auto& p : providers_)
    if (usable(p))
      for (auto& m : p.models)
        if (m.free()) return resolve(p.id + "/" + m.id);
  for (auto& p : providers_)
    if (usable(p) && !p.keyless && !p.models.empty()) return resolve(p.id + "/" + p.models.front().id);
  for (auto& p : providers_)
    if (p.keyless && !p.models.empty()) return resolve(p.id + "/" + p.models.front().id);
  return fail("no model provider is set up. Add a key with `shaman auth login <provider>` (e.g. opencode, anthropic, "
              "openai, google, openrouter) or set OPENCODE_API_KEY, ANTHROPIC_API_KEY, OPENAI_API_KEY, GEMINI_API_KEY, "
              "...; or start Ollama or LM Studio and run `shaman models --refresh`. `shaman models` shows what is available.");
}

std::vector<std::string> Registry::free_fallbacks(std::string_view ref) const {
  std::vector<std::string> out;
  for (auto& p : providers_)
    if (usable(p))
      for (auto& m : p.models)
        if (m.free() && (m.tuned || !config_.tuned_only) && p.id + "/" + m.id != ref) out.push_back(p.id + "/" + m.id);
  return out;
}

}  // namespace shaman::provider
