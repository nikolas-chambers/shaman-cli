#include "shaman/provider/anthropic.hpp"

#include "shaman/core/log.hpp"
#include "shaman/http/http.hpp"
#include "shaman/http/sse.hpp"

namespace shaman::provider {

using namespace llm;

static int64_t thinking_budget(const std::string& effort) {
  if (effort == "low") return 2'048;
  if (effort == "medium") return 8'192;
  if (effort == "high") return 24'576;
  return 0;
}

Json anthropic_body(const ChatRequest& req, int64_t default_max_tokens) {
  const int64_t budget = thinking_budget(req.reasoning_effort);
  Json messages = Json::array();
  auto push = [&](const char* role, Json block) {
    if (!messages.empty() && messages.back()["role"] == role) messages.back()["content"].push_back(std::move(block));
    else messages.push_back({{"role", role}, {"content", Json::array({std::move(block)})}});
  };
  for (auto& m : req.messages) {
    const char* role = m.role == Role::user ? "user" : "assistant";
    for (auto& p : m.parts) {
      if (auto* t = std::get_if<TextPart>(&p)) {
        if (!t->text.empty()) push(role, {{"type", "text"}, {"text", t->text}});
      } else if (auto* i = std::get_if<ImagePart>(&p)) {
        push(role, {{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", i->media_type}, {"data", i->data}}}});
      } else if (auto* c = std::get_if<ToolCallPart>(&p)) {
        push(role, {{"type", "tool_use"}, {"id", c->id}, {"name", c->name}, {"input", c->input}});
      } else if (auto* r = std::get_if<ToolResultPart>(&p)) {
        Json content = r->output;
        if (!r->images.empty()) {
          content = Json::array({{{"type", "text"}, {"text", r->output}}});
          for (auto& i : r->images)
            content.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", i.media_type}, {"data", i.data}}}});
        }
        push(role, {{"type", "tool_result"}, {"tool_use_id", r->call_id}, {"content", content}, {"is_error", r->is_error}});
      }
      else if (auto* rp = std::get_if<ReasoningPart>(&p); rp && budget > 0 && m.role == Role::assistant) {
        // Only signed thinking can go back (and must, for tool loops); unsigned text is dropped.
        if (!rp->signature.empty()) push(role, {{"type", "thinking"}, {"thinking", rp->text}, {"signature", rp->signature}});
        else if (rp->meta.is_object() && rp->meta.contains("redacted"))
          push(role, {{"type", "redacted_thinking"}, {"data", rp->meta["redacted"]}});
      }
    }
  }
  // Cache the conversation prefix: mark the last block of the final message.
  if (!messages.empty() && !messages.back()["content"].empty())
    messages.back()["content"].back()["cache_control"] = {{"type", "ephemeral"}};

  Json body = {{"model", req.model}, {"messages", messages}, {"stream", true},
               {"max_tokens", req.max_tokens > 0 ? req.max_tokens : default_max_tokens}};
  if (!req.system.empty())
    body["system"] = Json::array({{{"type", "text"}, {"text", req.system}, {"cache_control", {{"type", "ephemeral"}}}}});
  if (!req.tools.empty()) {
    Json tools = Json::array();
    for (auto& t : req.tools) tools.push_back({{"name", t.name}, {"description", t.description}, {"input_schema", t.parameters}});
    tools.back()["cache_control"] = {{"type", "ephemeral"}};
    body["tools"] = tools;
  }
  if (!req.tool_choice.empty()) {
    if (req.tool_choice == "none") body["tool_choice"] = {{"type", "none"}};
    else if (req.tool_choice == "any") body["tool_choice"] = {{"type", "any"}};
    else if (req.tool_choice.starts_with("tool:"))
      body["tool_choice"] = {{"type", "tool"}, {"name", req.tool_choice.substr(5)}};
  }
  if (budget > 0) {
    body["thinking"] = {{"type", "enabled"}, {"budget_tokens", budget}};
    body["max_tokens"] = std::max<int64_t>(body["max_tokens"].get<int64_t>(), budget + 8'192);
  } else if (req.temperature) {
    body["temperature"] = *req.temperature;  // not allowed together with thinking
  }
  if (req.extra_body.is_object()) body.merge_patch(req.extra_body);
  return body;
}

void AnthropicDecoder::feed(const std::string& event, const Json& d, const EventSink& sink) {
  auto type = d.value("type", event);
  if (type == "message_start") {
    auto u = d["message"].value("usage", Json::object());
    usage_.input = u.value("input_tokens", 0) + u.value("cache_read_input_tokens", 0) + u.value("cache_creation_input_tokens", 0);
    usage_.cache_read = u.value("cache_read_input_tokens", 0);
    usage_.output = u.value("output_tokens", 0);
  } else if (type == "content_block_start") {
    auto& cb = d["content_block"];
    blocks_[d.value("index", 0)] = {cb.value("type", ""), cb.value("id", ""), cb.value("name", ""), ""};
    if (cb.value("type", "") == "redacted_thinking") sink(ReasoningDone{"", {{"redacted", cb.value("data", "")}}});
  } else if (type == "content_block_delta") {
    auto& delta = d["delta"];
    auto dt = delta.value("type", "");
    if (dt == "text_delta") sink(TextDelta{delta.value("text", "")});
    else if (dt == "thinking_delta") sink(ReasoningDelta{delta.value("thinking", "")});
    else if (dt == "input_json_delta") blocks_[d.value("index", 0)].json += delta.value("partial_json", "");
    else if (dt == "signature_delta") blocks_[d.value("index", 0)].json += delta.value("signature", "");
  } else if (type == "content_block_stop") {
    auto it = blocks_.find(d.value("index", 0));
    if (it != blocks_.end() && it->second.type == "thinking") sink(ReasoningDone{it->second.json, Json()});
    if (it != blocks_.end() && it->second.type == "tool_use") {
      Json input = Json::object();
      if (!it->second.json.empty()) {
        try {
          input = Json::parse(it->second.json);
        } catch (...) {
          input = {{"__invalid_json", it->second.json}};
        }
      }
      sink(ToolCallEvent{{it->second.id, it->second.name, input}});
    }
  } else if (type == "message_delta") {
    auto reason = d["delta"].value("stop_reason", "");
    finish_ = reason == "end_turn" || reason == "stop_sequence" ? Finish::stop
            : reason == "tool_use" ? Finish::tool_calls
            : reason == "max_tokens" ? Finish::length
            : reason == "refusal" ? Finish::content_filter : Finish::unknown;
    if (auto u = d.find("usage"); u != d.end()) usage_.output = u->value("output_tokens", usage_.output);
  } else if (type == "message_stop") {
    sink(UsageEvent{usage_});
    sink(FinishEvent{finish_});
  } else if (type == "error") {
    auto e = d.value("error", Json::object());
    auto etype = e.value("type", "");
    error_ = Error{e.value("message", "stream error"), 0, etype == "overloaded_error" || etype == "api_error" || etype == "rate_limit_error"};
  }
}

Result<void> AnthropicProvider::stream(const ChatRequest& req, const EventSink& sink) {
  Json body = anthropic_body(req, max_tokens_);
  log::trace("request", {{"url", endpoint_.base_url + "/messages"}, {"body", body}});
  http::Request hr;
  if (req.timeout_s > 0) hr.timeout_s = req.timeout_s;
  hr.method = "POST";
  hr.url = endpoint_.base_url + "/messages";
  hr.body = body.dump();
  hr.cancel = req.cancel;
  hr.headers = {{"Content-Type", "application/json"}, {"Accept", "text/event-stream"}, {"anthropic-version", "2023-06-01"}};
  if (!endpoint_.api_key.empty()) {
    hr.headers.emplace_back("x-api-key", endpoint_.api_key);
    hr.headers.emplace_back("Authorization", "Bearer " + endpoint_.api_key);  // gateways such as Zen
  }
  for (auto& [k, v] : endpoint_.headers) hr.headers.emplace_back(k, v);

  AnthropicDecoder decoder;
  http::SseParser sse;
  auto res = http::stream(hr, [&](std::string_view chunk) {
    sse.feed(chunk, [&](const http::SseEvent& ev) {
      try {
        auto j = Json::parse(ev.data);
        log::trace("chunk", j);
        decoder.feed(ev.event, j, sink);
      } catch (const Json::exception& e) {
        log::debug(log::Cat::provider, "bad event ({}): {}", e.what(), ev.data);
      }
    });
    return !decoder.error();
  });
  if (!res) return std::unexpected(res.error());
  if (req.on_response) req.on_response(*res);
  if (res->status >= 300) {
    std::string msg = res->body.substr(0, 500);
    try {
      msg = Json::parse(res->body)["error"].value("message", msg);
    } catch (...) {
    }
    Error e{std::format("HTTP {}: {}", res->status, msg), int(res->status),
            res->status == 429 || res->status == 408 || res->status == 529 || res->status >= 500};
    if (res->status == 429) e.retry_after_s = res->retry_after_s();
    return std::unexpected(e);
  }
  if (auto e = decoder.error()) return std::unexpected(*e);
  return {};
}

}  // namespace shaman::provider
