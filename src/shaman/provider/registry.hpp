#pragma once

#include <chrono>
#include <mutex>
#include <memory>
#include <string>
#include <vector>

#include "shaman/auth/auth.hpp"
#include "shaman/config/config.hpp"
#include "shaman/provider/provider.hpp"

namespace shaman::provider {

struct Resolved {
  ProviderInfo provider;
  ModelInfo model;
  Endpoint endpoint;
  Api api = Api::openai_chat;
  std::string variant;
  std::string ref() const { return provider.id + "/" + model.id + (variant.empty() ? "" : "#" + variant); }
  std::unique_ptr<Provider> connect() const { return make(api, endpoint, model.output); }
};

struct KeyInfo {
  std::string key;
  std::string source;  // "env NAME", "auth", "config", "none (local)", ""
};

// Built-in providers merged with config `provider` entries, plus key lookup:
// config apiKey > saved auth > environment.
class Registry {
 public:
  // `model_enrichments` are plugin-supplied curated model entries, applied
  // over the built-in catalog and under user config `provider` entries.
  Registry(const Config& config, const auth::Store& auth, const Json& model_enrichments = Json::array());

  const std::vector<ProviderInfo>& providers() const { return providers_; }
  const ProviderInfo* find(const std::string& id) const;

  KeyInfo key(const ProviderInfo& p) const;
  bool usable(const ProviderInfo& p) const;
  // The models to list: with tunedOnly (the default), only those tuned for shaman, best first.
  std::vector<ModelInfo> visible_models(const ProviderInfo& p) const;
  // The best tuned model of a provider with a key, other than `except`.
  std::optional<std::string> best_tuned(std::string_view except = "") const;

  // "provider/model", or a bare model id when unambiguous.
  Result<Resolved> resolve(std::string_view ref) const;
  // Config `model`, $SHAMAN_MODEL, else the first free model.
  Result<Resolved> default_model() const;
  // Free models to try after `ref` fails, in preference order.
  std::vector<std::string> free_fallbacks(std::string_view ref) const;

 private:
  void apply_tuned(const Json& tuned);
  void apply_config(const Json& providers);
  void apply_model_enrichments(const Json& enrichments);
  const Config& config_;
  const auth::Store& auth_;
  std::vector<ProviderInfo> providers_;
  std::map<std::string, std::string> config_keys_;
  // apiKeyCommand output, reused for a while (cloud tokens typically last an hour)
  struct CachedKey { std::string key; std::chrono::steady_clock::time_point at; };
  mutable std::map<std::string, CachedKey> command_keys_;
  mutable std::mutex command_mu_;
};

}  // namespace shaman::provider
