#include <filesystem>

#include "shaman/auth/auth.hpp"
#include "shaman/config/config.hpp"
#include "shaman/http/sse.hpp"
#include "shaman/provider/openai_chat.hpp"
#include "shaman/provider/registry.hpp"
#include "test.hpp"

using namespace shaman;

TEST(sse_split_chunks) {
  http::SseParser p;
  std::vector<http::SseEvent> got;
  auto h = [&](const http::SseEvent& e) { got.push_back(e); };
  p.feed("data: {\"a\"", h);
  p.feed(":1}\r\n\r\n: keepalive\n\nevent: x\ndata: one\ndata: two\n", h);
  p.feed("\n", h);
  CHECK_EQ(got.size(), size_t(2));
  CHECK_EQ(got[0].data, std::string("{\"a\":1}"));
  CHECK_EQ(got[1].event, std::string("x"));
  CHECK_EQ(got[1].data, std::string("one\ntwo"));
}

TEST(openai_decoder_text_and_tools) {
  provider::OpenAIChatDecoder d;
  std::string text;
  std::vector<llm::ToolCallPart> calls;
  llm::Finish finish = llm::Finish::unknown;
  llm::Usage usage;
  auto sink = [&](const llm::StreamEvent& ev) {
    if (auto* t = std::get_if<llm::TextDelta>(&ev)) text += t->text;
    if (auto* c = std::get_if<llm::ToolCallEvent>(&ev)) calls.push_back(c->call);
    if (auto* f = std::get_if<llm::FinishEvent>(&ev)) finish = f->reason;
    if (auto* u = std::get_if<llm::UsageEvent>(&ev)) usage = u->usage;
  };
  d.feed(Json::parse(R"({"choices":[{"delta":{"content":"Hel"}}]})"), sink);
  d.feed(Json::parse(R"({"choices":[{"delta":{"content":"lo"}}]})"), sink);
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"c1","function":{"name":"read","arguments":"{\"filePath\":"}}]}}]})"), sink);
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"function":{"arguments":"\"a.txt\"}"}}]}}]})"), sink);
  d.feed(Json::parse(R"({"choices":[{"delta":{},"finish_reason":"tool_calls"}]})"), sink);
  d.feed(Json::parse(R"({"choices":[],"usage":{"prompt_tokens":10,"completion_tokens":5}})"), sink);
  d.finish(sink);
  CHECK_EQ(text, std::string("Hello"));
  CHECK_EQ(calls.size(), size_t(1));
  CHECK_EQ(calls[0].name, std::string("read"));
  CHECK_EQ(calls[0].input["filePath"].get<std::string>(), std::string("a.txt"));
  CHECK(finish == llm::Finish::tool_calls);
  CHECK_EQ(usage.input, int64_t(10));
}

TEST(openai_decoder_bad_arguments) {
  provider::OpenAIChatDecoder d;
  llm::ToolCallPart call;
  auto sink = [&](const llm::StreamEvent& ev) {
    if (auto* c = std::get_if<llm::ToolCallEvent>(&ev)) call = c->call;
  };
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"x","function":{"name":"bash","arguments":"{oops"}}]}}]})"), sink);
  d.finish(sink);
  CHECK(call.input.contains("__invalid_json"));
}

TEST(openai_body_roundtrip) {
  llm::ChatRequest req;
  req.model = "big-pickle";
  req.system = "sys";
  req.messages.push_back(llm::Message::user("hi"));
  req.messages.push_back({llm::Role::assistant, {llm::TextPart{"ok"}, llm::ToolCallPart{"c1", "read", {{"filePath", "a"}}}}});
  req.messages.push_back({llm::Role::user, {llm::ToolResultPart{"c1", "read", "contents", false}}});
  req.tools.push_back({"read", "Read a file", {{"type", "object"}}});
  auto body = provider::openai_chat_body(req);
  auto& m = body["messages"];
  CHECK_EQ(m.size(), size_t(4));
  CHECK_EQ(m[0]["role"].get<std::string>(), std::string("system"));
  CHECK_EQ(m[2]["tool_calls"][0]["function"]["arguments"].get<std::string>(), std::string("{\"filePath\":\"a\"}"));
  CHECK_EQ(m[3]["role"].get<std::string>(), std::string("tool"));
  CHECK_EQ(m[3]["tool_call_id"].get<std::string>(), std::string("c1"));
  CHECK(body["stream"].get<bool>());
}

TEST(openai_thought_signature_roundtrip) {
  provider::OpenAIChatDecoder d;
  llm::ToolCallPart call;
  auto sink = [&](const llm::StreamEvent& ev) {
    if (auto* c = std::get_if<llm::ToolCallEvent>(&ev)) call = c->call;
  };
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"a","extra_content":{"google":{"thought_signature":"SIG"}},
         "function":{"name":"ls","arguments":"{}"}}]}}]})"), sink);
  d.finish(sink);
  CHECK_EQ(call.meta["extra_content"]["google"]["thought_signature"].get<std::string>(), std::string("SIG"));
  llm::ChatRequest req;
  req.messages.push_back({llm::Role::assistant, {call}});
  auto body = provider::openai_chat_body(req);
  CHECK_EQ(body["messages"][0]["tool_calls"][0]["extra_content"]["google"]["thought_signature"].get<std::string>(), std::string("SIG"));
  CHECK_EQ(llm::message_from_json(llm::to_json(req.messages[0])).tool_calls()[0].meta, call.meta);  // persisted
}

TEST(openai_gemini_accepts_other_models_tool_calls) {
  llm::ToolCallPart one{"a", "ls", Json::object(), Json()}, two{"b", "ls", Json::object(), Json()};
  llm::ChatRequest req;
  req.messages.push_back({llm::Role::assistant, {one, two}});
  req.model = "gemini-3.5-flash";
  auto calls = provider::openai_chat_body(req)["messages"][0]["tool_calls"];
  CHECK_EQ(calls[0]["extra_content"]["google"]["thought_signature"].get<std::string>(),
           std::string("skip_thought_signature_validator"));
  CHECK(!calls[1].contains("extra_content"));
  req.model = "gpt-oss-120b";
  CHECK(!provider::openai_chat_body(req)["messages"][0]["tool_calls"][0].contains("extra_content"));
}

TEST(openai_tool_calls_without_text) {
  llm::ChatRequest req;
  req.messages.push_back({llm::Role::assistant, {llm::ToolCallPart{"a", "ls", Json::object(), Json()}}});
  req.model = "gpt-oss-120b";
  CHECK(provider::openai_chat_body(req)["messages"][0]["content"].is_null());
  req.model = "@cf/openai/gpt-oss-120b";
  CHECK_EQ(provider::openai_chat_body(req)["messages"][0]["content"].get<std::string>(), std::string());
}

TEST(plugin_model_enrichment_precedence) {
  Config cfg;
  cfg.provider = Json::parse(R"({"anthropic":{"models":{"claude-sonnet-5":{"timeout":42}}}})");
  auth::Store auth(std::filesystem::temp_directory_path() / "shaman-test-auth-missing.json", false);
  Json enrichments = Json::parse(R"([
    {"provider":"anthropic","id":"claude-sonnet-5","timeout":300,"context":999000,
     "cost":{"input":2,"output":10,"cacheRead":0.2},"supportsTemperature":false,"supportsReasoning":true,"structuredOutput":false},
    {"provider":"anthropic","id":"claude-new-1","timeout":111,"output":222},
    {"provider":"nope-no-base","id":"ghost-1","timeout":5},
    {"provider":"acme","providerName":"Acme","id":"acme-1","baseURL":"https://acme.example/v1","env":["ACME_KEY"]}
  ])");
  provider::Registry reg(cfg, auth, enrichments);
  auto* anthropic = reg.find("anthropic");
  CHECK(anthropic != nullptr);
  const provider::ModelInfo* sonnet = nullptr;
  const provider::ModelInfo* added = nullptr;
  for (auto& m : anthropic->models) {
    if (m.id == "claude-sonnet-5") sonnet = &m;
    if (m.id == "claude-new-1") added = &m;
  }
  CHECK(sonnet != nullptr);
  CHECK_EQ(sonnet->timeout_s, 42);        // user config beats plugin
  CHECK_EQ(sonnet->context, int64_t(999'000));  // plugin beats built-in catalog
  CHECK_EQ(sonnet->cost_cache_read, 0.2);       // cache-read pricing parsed
  CHECK(sonnet->supports_temperature && !*sonnet->supports_temperature);
  CHECK(sonnet->supports_reasoning && *sonnet->supports_reasoning);
  CHECK(sonnet->supports_structured_output && !*sonnet->supports_structured_output);
  CHECK(added != nullptr);                // unknown model on known provider is added
  CHECK_EQ(added->timeout_s, 111);
  CHECK_EQ(added->output, int64_t(222));
  CHECK(reg.find("nope-no-base") == nullptr);  // unknown provider without baseURL is skipped
  auto* acme = reg.find("acme");
  CHECK(acme != nullptr);                 // unknown provider with baseURL is created
  CHECK_EQ(acme->models.size(), size_t(1));
  CHECK_EQ(acme->models[0].id, std::string("acme-1"));
}

TEST(openai_parallel_calls_same_index) {
  provider::OpenAIChatDecoder d;
  std::vector<llm::ToolCallPart> calls;
  auto sink = [&](const llm::StreamEvent& ev) {
    if (auto* c = std::get_if<llm::ToolCallEvent>(&ev)) calls.push_back(c->call);
  };
  // Gemini-style: each parallel call arrives whole, all with index 0
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"a","function":{"name":"bash","arguments":"{\"command\":\"ls\"}"}}]}}]})"), sink);
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"b","function":{"name":"batch","arguments":"{}"}}]}}]})"), sink);
  d.feed(Json::parse(R"({"choices":[{"delta":{"tool_calls":[{"index":0,"id":"c","function":{"name":"memory","arguments":"{\"action\":\"view\"}"}}]}}]})"), sink);
  d.finish(sink);
  CHECK_EQ(calls.size(), size_t(3));
  CHECK_EQ(calls[1].name, std::string("batch"));
  CHECK_EQ(calls[2].input["action"].get<std::string>(), std::string("view"));
}
