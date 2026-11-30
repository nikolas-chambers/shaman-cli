#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "shaman/core/json.hpp"

// Provider-neutral conversation model. Providers translate to and from their
// wire formats; everything else in shaman speaks only these types.
namespace shaman::http { struct Response; }

namespace shaman::llm {

enum class Role { user, assistant };

struct TextPart { std::string text; };
struct ReasoningPart {
  std::string text;
  std::string signature;  // Anthropic: signed thinking must be sent back unchanged in tool loops
  Json meta;              // OpenAI Responses: the reasoning item (with encrypted content), replayed verbatim
};
struct ToolCallPart {
  std::string id;
  std::string name;
  Json input = Json::object();
  Json meta;  // opaque provider data that must be echoed back (e.g. Gemini thought signatures)
};
struct ImagePart {
  std::string media_type;  // image/png, image/jpeg, ...
  std::string data;        // base64
};
struct ToolResultPart {
  std::string call_id;
  std::string name;
  std::string output;
  bool is_error = false;
  std::string title;  // UI summary ("Read src/main.cpp"); not sent to models
  std::vector<ImagePart> images;  // e.g. a screenshot the tool produced or read
  std::string diff;               // file changes for display; not sent to models
};

using Part = std::variant<TextPart, ReasoningPart, ImagePart, ToolCallPart, ToolResultPart>;

struct Message {
  Role role = Role::user;
  std::vector<Part> parts;

  std::string text() const;  // concatenated TextParts
  std::vector<ToolCallPart> tool_calls() const;
  bool has_images() const;
  static Message user(std::string text);
};

Json to_json(const Message& m);
Message message_from_json(const Json& j);

struct ToolSpec {
  std::string name;
  std::string description;
  Json parameters;  // JSON Schema
};

struct ChatRequest {
  std::string model;
  std::string system;
  std::vector<Message> messages;
  std::vector<ToolSpec> tools;
  std::optional<double> temperature;
  int max_tokens = 0;  // 0 = provider default
  std::string reasoning_effort;  // "", "low", "medium", "high": how hard reasoning models think
  int timeout_s = 0;  // 0 = provider default
  std::string cache_key;  // stable session id for providers with explicit prompt caching
  Json response_format;   // structured output request (OpenAI-compatible endpoints)
  std::string tool_choice;  // auto | none | required | tool:<name>
  Json extra_body = Json::object();  // provider/model "body" options, merged into the request last
  std::function<void(const shaman::http::Response&)> on_response;  // lets callers read rate-limit headers
  std::atomic<bool>* cancel = nullptr;
};

struct Usage {
  int64_t input = 0;
  int64_t output = 0;
  int64_t cache_read = 0;
  int64_t reasoning = 0;
  int64_t total() const { return input + output; }
};

enum class Finish { stop, tool_calls, length, content_filter, unknown };

// Streaming events, in arrival order. Tool calls are delivered whole, once
// their arguments have finished streaming.
struct TextDelta { std::string text; };
struct ReasoningDelta { std::string text; };
struct ReasoningDone { std::string signature; Json meta; };  // ends a reasoning block
struct ToolCallEvent { ToolCallPart call; };
struct UsageEvent { Usage usage; };
struct FinishEvent { Finish reason; };
using StreamEvent = std::variant<TextDelta, ReasoningDelta, ReasoningDone, ToolCallEvent, UsageEvent, FinishEvent>;

std::string_view to_string(Finish f);

}  // namespace shaman::llm
