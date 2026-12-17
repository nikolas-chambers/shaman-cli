#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "shaman/core/result.hpp"
#include "shaman/llm/message.hpp"
#include "shaman/usage/usage.hpp"

namespace shaman::provider {

// Wire protocol spoken by an endpoint. OpenAI-style chat completions covers
// most providers (OpenAI, OpenRouter, Groq, DeepSeek, xAI, Gemini's OpenAI
// endpoint, Ollama, LM Studio, ...); Anthropic has its own Messages API.
enum class Api { openai_chat, anthropic_messages, openai_responses };

std::string_view to_string(Api api);
std::optional<Api> parse_api(std::string_view s);

struct ModelInfo {
  std::string id;
  std::string name;
  int64_t context = 128'000;
  int64_t output = 16'384;
  double cost_input = 0;   // USD per 1M tokens
  double cost_output = 0;
  double cost_cache_read = 0;  // USD per 1M cached-read tokens; 0 = unknown (heuristic applies)
  int timeout_s = 0;       // per-model request timeout; 0 = provider default
  bool vision = false;
  bool is_free = false;    // served at no cost (eligible for the free fallback chain)
  int tuned = 0;           // rank in tuned.json (1 = first choice); 0 = not tuned for shaman
  std::optional<Api> api;  // overrides the provider's protocol for this model
  std::optional<double> temperature;  // default temperature for this model
  std::string reasoning_effort;       // default reasoning effort (low | medium | high)
  Json body = Json::object();         // extra request fields, e.g. {"top_p": 0.9}
  Json context_options = Json::object();  // "context": {...} tweaks for this model (see session::ContextSettings)
  Json tools = Json::object();        // tool toggles for this model, like an agent's {"websearch": false}
  usage::Limits limits;               // optional rpm/rpd/tpm/tpd budget (0 = unlimited)
  Json response_format;               // structured output schema, e.g. {"type":"json_object"}
  std::string tool_choice;            // auto | none | required | tool:<name>
  int64_t max_tokens = 0;             // explicit request cap; 0 = min(output, 16384)
  std::optional<bool> supports_temperature;         // nullopt = unknown (assume yes)
  std::optional<bool> supports_reasoning;           // nullopt = unknown (assume yes)
  std::optional<bool> supports_structured_output;   // nullopt = unknown (assume yes)
  bool free() const { return is_free; }
};

struct ProviderInfo {
  std::string id;
  std::string name;
  Api api = Api::openai_chat;
  std::string base_url;
  std::vector<std::string> env;           // env vars that may hold an API key
  bool keyless = false;                   // local servers that need no key at all
  bool any_model = true;                  // accept model ids outside `models` once usable
  std::string key_url;                    // where to get a key, shown by `shaman auth`
  std::map<std::string, std::string> headers;
  std::vector<ModelInfo> models;
  Json body = Json::object();  // extra request fields for every model of this provider
  std::string auth_header;     // send the key in this header instead of "Authorization: Bearer" (Azure: api-key)
  std::string key_command;     // shell command printing a key or token (gcloud, vault, 1password, ...)
  usage::Limits limits;        // defaults inherited by this provider's models
  Json response_format;
  std::string tool_choice;
  int64_t max_tokens = 0;
  std::string credit_url;  // optional GET endpoint returning remaining USD budget
};

struct Endpoint {
  std::string base_url;
  std::string api_key;
  std::string auth_header;  // empty: Authorization: Bearer <key>
  std::map<std::string, std::string> headers;
  std::string credit_url;
};

using EventSink = std::function<void(const llm::StreamEvent&)>;

class Provider {
 public:
  virtual ~Provider() = default;
  // Stream one completion. Errors carry `retryable` for 429/5xx/network.
  virtual Result<void> stream(const llm::ChatRequest& req, const EventSink& sink) = 0;
};

std::unique_ptr<Provider> make(Api api, Endpoint endpoint, int64_t max_output = 16384);

}  // namespace shaman::provider
