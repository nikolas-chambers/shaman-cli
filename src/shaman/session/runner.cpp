#include "shaman/session/runner.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <set>
#include <thread>

#include "shaman/agent/prompts.hpp"
#include "shaman/core/id.hpp"
#include "shaman/core/log.hpp"
#include "shaman/core/paths.hpp"
#include "shaman/core/strings.hpp"
#include "shaman/hooks/hooks.hpp"
#include "shaman/provider/budget.hpp"
#include "shaman/sandbox/sandbox.hpp"
#include "shaman/session/context_provider.hpp"
#include "shaman/session/format.hpp"
#include "shaman/session/input.hpp"
#include "shaman/session/redact.hpp"
#include "shaman/session/snapshot.hpp"
#include "shaman/session/system_prompt.hpp"

namespace shaman::session {

ContextSettings ContextSettings::resolve(const Json& config_context, const Json& model_context) {
  ContextSettings c;
  for (const Json* src : {&config_context, &model_context}) {
    if (!src->is_object()) continue;
    c.prune_at = std::clamp(src->value("pruneAt", c.prune_at), 0.1, 0.95);
    c.compact_at = std::clamp(src->value("compactAt", c.compact_at), 0.2, 0.98);
    c.keep_tool_outputs = std::max(0, src->value("keepToolOutputs", c.keep_tool_outputs));
    c.max_tool_output = src->value("maxToolOutput", c.max_tool_output);
    if (src->contains("limit") && (*src)["limit"].is_number()) c.limit = (*src)["limit"].get<int64_t>();
  }
  return c;
}

bool model_allows_tool(const Json& tools, const std::string& name) {
  if (!tools.is_object() || tools.empty()) return true;
  if (auto it = tools.find(name); it != tools.end() && it->is_boolean()) return it->get<bool>();
  if (auto it = tools.find("*"); it != tools.end() && it->is_boolean()) return it->get<bool>();
  return true;
}

// Read-only tools have no shared side effects, so consecutive ones can run at once.
bool parallel_safe(const std::string& name) {
  static const std::set<std::string> safe{"read", "glob", "grep", "list", "symbols", "bash_output", "mcp_resources"};
  return safe.contains(name);
}

// Per-request tool routing, as Claude Code does it: tool schemas are re-sent on every step, so the core tools
// always go out and the other built-ins are listed by name in tool_search, which loads them on demand. Plugin and
// MCP pack tools are also sent when the request is about their subject (browser, database, ...).
enum class ToolBundle { core, web, jobs, delegate, notebook, code, plan, extra, browser, database, security, docs, github,
                        memory, observability, unknown };

std::string bundle_name(ToolBundle b) {
  switch (b) {
    case ToolBundle::web: return "web";
    case ToolBundle::jobs: return "jobs";
    case ToolBundle::delegate: return "delegate";
    case ToolBundle::notebook: return "notebook";
    case ToolBundle::code: return "code";
    case ToolBundle::plan: return "plan";
    case ToolBundle::extra: return "extra";
    case ToolBundle::browser: return "browser";
    case ToolBundle::database: return "database";
    case ToolBundle::security: return "security";
    case ToolBundle::docs: return "docs";
    case ToolBundle::github: return "github";
    case ToolBundle::memory: return "memory";
    case ToolBundle::observability: return "observability";
    default: return "core";
  }
}

ToolBundle tool_bundle(const llm::ToolSpec& spec) {
  static const std::map<std::string, ToolBundle> builtin = {
      {"read", ToolBundle::core}, {"write", ToolBundle::core}, {"edit", ToolBundle::core}, {"bash", ToolBundle::core},
      {"glob", ToolBundle::core}, {"grep", ToolBundle::core}, {"list", ToolBundle::core}, {"plan_exit", ToolBundle::core},
      {"task", ToolBundle::core}, {"skill", ToolBundle::core},
      {"webfetch", ToolBundle::web}, {"websearch", ToolBundle::web}, {"http", ToolBundle::web},
      {"bash_output", ToolBundle::jobs}, {"bash_input", ToolBundle::jobs}, {"bash_kill", ToolBundle::jobs},
      {"task_output", ToolBundle::delegate},
      {"notebook_edit", ToolBundle::notebook}, {"symbols", ToolBundle::code}, {"lsp", ToolBundle::code},
      {"todowrite", ToolBundle::plan}, {"todoread", ToolBundle::plan}, {"memory", ToolBundle::memory},
      {"multiedit", ToolBundle::extra}, {"apply_patch", ToolBundle::extra}, {"batch", ToolBundle::extra},
      {"question", ToolBundle::extra}, {"mcp_resources", ToolBundle::extra}};
  if (auto it = builtin.find(spec.name); it != builtin.end()) return it->second;
  auto name = str::lower(spec.name);
  auto desc = str::lower(spec.description);
  auto prefix = name.substr(0, name.find('_'));
  auto has = [&](std::string_view word) { return name.find(word) != std::string::npos || desc.find(word) != std::string::npos; };
  if (prefix == "meko" || name.find("context_search") != std::string::npos || name.find("memory_") != std::string::npos)
    return ToolBundle::memory;
  if (prefix == "playwright" || prefix == "chrome" || has("playwright") || has("browser") || has("chrome-devtools") ||
      has("screenshot"))
    return ToolBundle::browser;
  if (prefix == "dbhub" || prefix == "supabase" || prefix == "neon" || prefix == "postgres" || prefix == "mysql" ||
      prefix == "sqlite" || has("database") || name.find("_sql") != std::string::npos)
    return ToolBundle::database;
  if (prefix == "context7" || prefix == "docs" || has("context7") || has("documentation") || has("knowledgebase"))
    return ToolBundle::docs;
  if (prefix == "github" || has("github") || has("pull_request"))
    return ToolBundle::github;
  if (prefix == "sentry" || has("sentry") || has("observability"))
    return ToolBundle::observability;
  if (has("semgrep") || has("aikido") || has("sonatype") || has("vulnerab") || has("security"))
    return ToolBundle::security;
  return ToolBundle::unknown;
}

std::set<std::string> bundles_for_prompt(std::string_view text) {
  auto lower = str::lower(std::string(text));
  auto has = [&](std::initializer_list<const char*> words) {
    for (auto w : words)
      if (lower.find(w) != std::string::npos) return true;
    return false;
  };
  std::set<std::string> out;
  if (has({"browser", "playwright", "chrome", "screenshot", "webpage", "website", "frontend", "web app", "localhost",
           ".tsx", ".jsx", ".html", ".css"}))
    out.insert("browser");
  if (has({"database", "postgres", "mysql", "sqlite", "supabase", "neon", "dbhub", "sql query", "schema migration"}))
    out.insert("database");
  if (has({"security", "vulnerab", "auth", "password", "secret", "token", "permission", "sandbox", "injection", "xss",
           "ssrf", "semgrep"}))
    out.insert("security");
  if (has({"documentation", "docs/", "api reference", "changelog", "readme"})) out.insert("docs");
  if (has({"github", "pull request", "issue", "ci failure", "github actions"})) out.insert("github");
  if (has({"memory", "remember", "previous", "earlier", "decision", "shared memory", "meko"})) out.insert("memory");
  if (has({"sentry", "observability", "incident", "production error"})) out.insert("observability");
  return out;
}

// tool_search's description: the names that can be loaded.
std::string deferred_list(const std::map<std::string, llm::ToolSpec>& specs) {
  std::string out = "Load more tools by name when the ones you have are not enough; they are ready on your next step. Available:";
  for (auto& [name, _] : specs) out += " " + name;
  return out;
}

std::string make_title(std::string_view text, size_t max) {
  // first non-empty line, whitespace collapsed, cut at a word boundary without splitting UTF-8
  std::string line;
  for (size_t pos = 0; pos < text.size() && line.empty();) {
    auto nl = text.find('\n', pos);
    auto piece = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
    for (char ch : piece) {
      bool space = ch == ' ' || ch == '\t' || ch == '\r';
      if (space) { if (!line.empty() && line.back() != ' ') line += ' '; }
      else line += ch;
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    if (nl == std::string_view::npos) break;
    pos = nl + 1;
  }
  if (line.size() <= max) return line;
  size_t cut = max;
  while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;  // not inside a code point
  auto space = line.rfind(' ', cut);
  if (space != std::string::npos && space > max / 2) cut = space;
  line.resize(cut);
  while (!line.empty() && std::string_view(" ,.;:-").find(line.back()) != std::string_view::npos) line.pop_back();
  return line + "…";
}

using namespace llm;

namespace {

// Rough token estimate (4 characters per token) of what a request will send.
int64_t estimate_tokens(const std::vector<Message>& ms) {
  size_t chars = 0;
  for (auto& m : ms)
    for (auto& p : m.parts) {
      if (auto* t = std::get_if<TextPart>(&p)) chars += t->text.size();
      else if (auto* r = std::get_if<ToolResultPart>(&p)) chars += r->output.size();
      else if (auto* c = std::get_if<ToolCallPart>(&p)) chars += c->input.dump().size();
    }
  return int64_t(chars / 4);
}

// System prompt, tool schemas and conversation together: what the next request actually sends.
int64_t request_tokens(const ChatRequest& req) {
  int64_t chars = req.system.size();
  for (auto& t : req.tools) chars += t.name.size() + t.description.size() + t.parameters.dump().size();
  return estimate_tokens(req.messages) + int64_t(chars / 4) + 64;
}

// Shrink old tool outputs in the outgoing request (never in the saved session)
// once the window is filling up, keeping the most recent `keep` tool results intact.
int prune_old_outputs(std::vector<Message>& ms, size_t keep) {
  size_t seen = 0;
  int pruned = 0;
  for (auto it = ms.rbegin(); it != ms.rend(); ++it)
    for (auto& p : it->parts)
      if (auto* r = std::get_if<ToolResultPart>(&p)) {
        if (++seen <= keep || r->output.size() < 600) continue;
        r->output = r->output.substr(0, 300) + std::format("\n[... {} characters pruned to save context; re-run the tool if you need them]",
                                                           r->output.size() - 300);
        r->images.clear();
        ++pruned;
      }
  return pruned;
}

// Subagent runs print nothing themselves; their tool calls surface as notices.
class QuietEvents final : public Events {
 public:
  QuietEvents(Events& parent, std::string agent) : parent_(parent), agent_(std::move(agent)) {}
  void tool_end(const ToolCallPart&, const tool::Output& out) override {
    parent_.notice(std::format("  {} > {}", agent_, out.title));
  }
  void notice(std::string_view n) override { parent_.notice(n); }

 private:
  Events& parent_;
  std::string agent_;
};

Snapshot snapshot_for(const std::filesystem::path& root) {
  return Snapshot(root, paths::data_dir() / "snapshots" / paths::project_id(root));
}

}  // namespace

Runner::Runner(Services services) : s_(std::move(services)) {
  if (s_.allow_all) mode_ = permission::Mode::yolo;
  else if (auto m = permission::parse_mode(s_.config->raw.value("mode", ""))) mode_ = *m;  // "mode" in config
}

Runner::~Runner() {
  for (auto& [_, t] : tasks_)
    if (t->thread.joinable()) t->thread.join();
  if (last_session_ && s_.hooks && s_.hooks->has(hooks::Event::session_end))
    s_.hooks->run(hooks::Event::session_end, last_session_->id, last_session_->agent,
                  {{"title", last_session_->title}, {"input_tokens", last_session_->usage.input},
                   {"output_tokens", last_session_->usage.output}, {"cost", last_session_->cost}});
}

permission::Gate& Runner::gate_for(const agent::Agent& agent) {
  auto& g = gates_[agent.name];
  if (!g) {
    auto rules = permission::Rules::defaults();
    // Per-server MCP permissions: "mcp": {"github": {"permission": "allow"}} or {"permission": {"create_issue": "ask"}}.
    // General "permission" rules below still win.
    Json mcp_rules = Json::object();
    if (auto servers = s_.config->raw.find("mcp"); servers != s_.config->raw.end() && servers->is_object())
      for (auto& [server, cfg] : servers->items()) {
        if (!cfg.is_object() || !cfg.contains("permission")) continue;
        const Json& p = cfg["permission"];
        if (p.is_string()) mcp_rules[server + "_*"] = p;
        else if (p.is_object())
          for (auto& [tool, action] : p.items()) mcp_rules[tool == "*" ? server + "_*" : server + "_" + tool] = action;
      }
    if (!mcp_rules.empty()) rules.push(permission::Rules::from_json({{"mcp", mcp_rules}}));
    rules.push(permission::Rules::from_json(s_.config->permission));
    rules.push(permission::Rules::from_json(agent.permission));
    permission::Hook hook;
    if (s_.plugins && !s_.plugins->empty())
      hook = [plugins = s_.plugins](const permission::Request& r) { return plugins->permission_ask(r); };
    auto asker = s_.asker;
    if (s_.hooks && s_.hooks->has(hooks::Event::notification) && asker) {
      asker = [inner = s_.asker, hooks = s_.hooks](const permission::Request& r) {
        hooks->run(hooks::Event::notification, "", "permission",
                   {{"message", "shaman needs your permission: " + r.title}, {"permission", r.permission}});
        return inner(r);
      };
    }
    g = std::make_unique<permission::Gate>(std::move(rules), asker, std::move(hook));
    g->follow(&mode_);
  }
  return *g;
}

Result<provider::Resolved> Runner::pick_model(const Info& session, const agent::Agent& agent,
                                              const std::optional<std::string>& override_ref) const {
  if (override_ref) return s_.providers->resolve(*override_ref);
  if (agent.model) return s_.providers->resolve(*agent.model);
  if (!session.model.empty()) return s_.providers->resolve(session.model);
  return s_.providers->default_model();
}

// A request this model cannot take at its size: HTTP 413, or a 400 that says the prompt/context is too long.
// Retrying it unchanged never helps (Groq's free tier returns 413 when one request exceeds its tokens-per-minute cap).
bool too_large(const Error& e) {
  if (e.code == 413) return true;
  if (e.code != 400) return false;
  std::string m = e.message;
  std::ranges::transform(m, m.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  for (auto s : {"context length", "context window", "maximum context", "too many tokens", "prompt is too long",
                 "input is too long", "request too large", "reduce the length", "token limit", "exceeds the maximum"})
    if (m.find(s) != std::string::npos) return true;
  return false;
}

// Shrink an outgoing request for one retry after "too large": old tool outputs pruned hard, long older texts cut
// in the middle. The system prompt and the latest message stay whole. Returns the estimated tokens saved.
int64_t compact_request(ChatRequest& req) {
  int64_t before = request_tokens(req);
  prune_old_outputs(req.messages, 1);
  for (size_t i = 0; i + 1 < req.messages.size(); ++i)
    for (auto& p : req.messages[i].parts)
      if (auto* t = std::get_if<TextPart>(&p); t && t->text.size() > 4000)
        t->text = t->text.substr(0, 1500) + std::format("\n[... {} characters cut to fit the model ...]\n", t->text.size() - 3000) +
                  t->text.substr(t->text.size() - 1500);
  return before - request_tokens(req);
}

Result<Runner::Turn> Runner::complete(provider::Resolved& model, const ChatRequest& base, Events& events) {
  // Retry transient failures with backoff, then walk the free fallback chain.
  std::vector<std::string> chain{model.ref()};
  if (s_.config->free_fallback && model.model.free())
    for (auto& f : s_.providers->free_fallbacks(model.ref())) chain.push_back(f);
  ChatRequest work = base;   // compacted once if a model says the request is too large
  bool compacted = false, widened = false;

  // When the network or a provider is down, give up quickly instead of walking every model with backoff:
  // a host that refuses connections is not retried and its other models are skipped, the chain is capped,
  // and after the first switch, fallback stops after about a minute.
  auto is_unreachable = [](const Error& e) {
    if (e.unreachable) return true;
    // Fallback for errors re-wrapped on the way up; curl's wording varies by version.
    for (auto s : {"Couldn't connect", "Could not connect", "Could not resolve", "Couldn't resolve", "Connection refused", "Failure when receiving data",
                   "timed out", "SSL connect error"})
      if (e.message.find(s) != std::string::npos) return true;
    return false;
  };
  std::set<std::string> dead_hosts;
  // Backoff that Stop interrupts within 100 ms instead of after the full delay.
  auto pause = [&](std::chrono::milliseconds total) {
    for (auto end = std::chrono::steady_clock::now() + total; std::chrono::steady_clock::now() < end;) {
      if (s_.cancel && s_.cancel->load()) return;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  };
  const auto started = std::chrono::steady_clock::now();
  constexpr size_t kMaxModels = 4;
  size_t tried = 0;
  Error last;
  bool retry_for_credit = false;
  auto available_usd = [&](const provider::Resolved& m, bool refresh) -> std::optional<double> {
    if (m.endpoint.credit_url.empty()) return std::nullopt;
    auto key = m.endpoint.credit_url + "|" + m.endpoint.base_url;
    auto& state = credits_[key];
    auto now = std::chrono::steady_clock::now();
    if (!refresh && state.valid && now - state.at < std::chrono::seconds(60)) return state.usd;
    if (auto usd = provider::remaining_credits(m.endpoint)) {
      state = {*usd, now, true};
      return *usd;
    }
    return state.valid ? std::optional<double>(state.usd) : std::nullopt;
  };
  for (size_t m = 0; m < chain.size(); ++m) {
    if (m > 0) {
      auto next = s_.providers->resolve(chain[m]);
      if (!next) continue;
      if (dead_hosts.contains(next->endpoint.base_url)) continue;
      // The time limit never blocks the first switch: an overloaded model can take minutes to say 503.
      bool out_of_time = tried >= 2 && std::chrono::steady_clock::now() - started > std::chrono::seconds(60);
      if (tried >= kMaxModels || out_of_time) {
        log::debug(log::Cat::provider, "fallback budget used ({} models)", tried);
        break;
      }
      events.notice(std::format("{} unavailable ({}); switching to {}", model.ref(), last.message, next->ref()));
      log::debug(log::Cat::provider, "fallback {} -> {}", model.ref(), next->ref());
      model = *next;
    }
    auto provider = model.connect();
    ++tried;
    // Rate limits are waited out like the leading CLIs do: up to 6 tries with backoff for a 429, 3 for other errors.
    for (int attempt = 0; attempt < 6; ++attempt) {
      if (s_.cancel && s_.cancel->load()) return fail("cancelled");
      if (attempt >= 3 && last.code != 429) break;
      bool credit_retry = retry_for_credit;
      retry_for_credit = false;
      if (credit_retry) {  // a refreshed budget is in hand; retry immediately with a smaller cap
      } else if (attempt > 0 && is_unreachable(last)) {  // one quick retry for a blip, then move on
        if (attempt > 1) break;
        pause(std::chrono::milliseconds(500));
      } else if (attempt > 0 && last.message != "empty response from model" && last.message != "request compacted") {
        int seconds = last.code != 429 ? (1 << attempt) : last.retry_after_s > 0 ? last.retry_after_s : std::min(30, 2 << attempt);
        if (seconds > 30) {  // honour long retry-after by moving on, not by blocking the user for minutes
          events.notice(std::format("rate limited for {}s; trying another model", seconds));
          break;
        }
        events.notice(std::format("retrying in {}s: {}", seconds, last.message));
        pause(std::chrono::seconds(seconds));
        if (s_.cancel && s_.cancel->load()) return fail("cancelled");
      }
      ChatRequest req = work;
      req.model = model.model.id;
      // Per-model tweaks: temperature and effort unless the agent (or /effort) set them, extra body fields.
      req.timeout_s = model.model.timeout_s;
      int64_t prompt_tokens = request_tokens(req);
      int64_t cap = model.model.max_tokens > 0 ? model.model.max_tokens
                                               : (prompt_tokens < 6000 ? 8192 : std::min<int64_t>(model.model.output, 16'384));
      if (auto usd = available_usd(model, credit_retry); usd && model.model.cost_output > 0) {
        double available = *usd - double(prompt_tokens) * model.model.cost_input / 1e6;
        int64_t affordable = int64_t(available * 1e6 / model.model.cost_output * 0.95) - 256;
        if (affordable < 256) {
          events.notice(std::format("insufficient credits for {} (${:.4f} left)", model.ref(), *usd));
          return fail("insufficient credits for " + model.ref());
        }
        if (affordable < cap) {
          events.notice(std::format("credit budget: max_tokens {} -> {}", cap, affordable));
          cap = affordable;
        }
      }
      req.max_tokens = cap;
      if (req.response_format.is_null()) req.response_format = model.model.response_format;
      if (req.tool_choice.empty()) req.tool_choice = model.model.tool_choice;
      if (!req.temperature) req.temperature = model.model.temperature;
      if (auto e = effort(); !e.empty()) req.reasoning_effort = e == "off" ? "" : e;
      else if (req.reasoning_effort.empty()) req.reasoning_effort = model.model.reasoning_effort;
      // Honour curated capability metadata: never send knobs the model rejects.
      if (model.model.supports_temperature && !*model.model.supports_temperature) req.temperature.reset();
      if (model.model.supports_reasoning && !*model.model.supports_reasoning) req.reasoning_effort.clear();
      if (model.model.supports_structured_output && !*model.model.supports_structured_output) req.response_format = Json(nullptr);
      req.extra_body = model.provider.body;
      req.extra_body.merge_patch(model.model.body);
      if (attempt > 0 && last.message == "empty response from model")  // identical retries tend to come back empty too
        req.messages.push_back(Message::user("(Your previous reply was empty. Continue with the task, using tools as needed.)"));
      if (s_.usage) {
        auto check = s_.usage->check(model.ref(), model.model.limits, request_tokens(req));
        for (int waits = 0; !check.allowed && check.wait_s <= 60 && waits < 3; ++waits) {  // per-minute limit: pace, don't fail
          events.notice(std::format("{}; waiting {}s", check.reason, check.wait_s));
          pause(std::chrono::seconds(std::max(1, check.wait_s)));
          if (s_.cancel && s_.cancel->load()) return fail("cancelled");
          check = s_.usage->check(model.ref(), model.model.limits, request_tokens(req));
        }
        if (!check.allowed) {
          events.notice(std::format("{} (free again in {}s); trying another model", check.reason, check.wait_s));
          last = Error{check.reason, 429, true, check.wait_s};
          break;
        }
      }
      Turn turn;
      std::string text, reasoning;
      auto flush = [&] {
        if (!reasoning.empty()) turn.message.parts.push_back(ReasoningPart{std::move(reasoning)}), reasoning.clear();
        if (!text.empty()) turn.message.parts.push_back(TextPart{std::move(text)}), text.clear();
      };
      bool streamed = false;
      auto r = provider->stream(req, [&](const StreamEvent& ev) {
        streamed = true;
        if (auto* t = std::get_if<TextDelta>(&ev)) text += t->text, events.text(t->text);
        else if (auto* rd = std::get_if<ReasoningDelta>(&ev)) reasoning += rd->text, events.reasoning(rd->text);
        else if (auto* done = std::get_if<ReasoningDone>(&ev)) {
          if (!text.empty()) turn.message.parts.push_back(TextPart{std::move(text)}), text.clear();
          turn.message.parts.push_back(ReasoningPart{std::move(reasoning), done->signature, done->meta});
          reasoning.clear();
        }
        else if (auto* tc = std::get_if<ToolCallEvent>(&ev)) flush(), turn.message.parts.push_back(tc->call);
        else if (auto* u = std::get_if<UsageEvent>(&ev)) turn.usage = u->usage;
        else if (auto* f = std::get_if<FinishEvent>(&ev)) turn.finish = f->reason;
      });
      flush();
      if (r && turn.message.parts.empty() && attempt < 2) {
        // Some models occasionally return an empty completion; one retry almost always fixes it.
        last = Error{"empty response from model", 0, true};
        log::debug(log::Cat::provider, "{} returned nothing; retrying", model.ref());
        continue;
      }
      if (r) {
        if (s_.usage) s_.usage->record(model.ref(), turn.usage);
        return turn;
      }
      last = r.error();
      log::debug(log::Cat::provider, "{} attempt {} failed: {}", model.ref(), attempt + 1, last.message);
      if (last.code == 402 && !model.endpoint.credit_url.empty()) {
        credits_.erase(model.endpoint.credit_url + "|" + model.endpoint.base_url);
        retry_for_credit = true;  // one fresh-budget retry, never a loop
        events.notice("credit check failed; refreshing budget and retrying once");
        continue;
      }
      if (too_large(last) && !streamed) {
        // Too big for THIS model: shrink once and retry it (keeps the user's choice), else try the next model.
        if (!compacted) {
          compacted = true;
          if (compact_request(work) * 100 >= request_tokens(base) * 15) {  // only worth it if it saves >= 15%
            events.notice(std::format("{}: request too large; retrying with a compacted prompt", model.ref()));
            last.message = "request compacted";  // not a backoff case
            continue;
          }
        }
        if (!widened && s_.config->free_fallback && m + 1 == chain.size()) {
          widened = true;  // nothing left in the chain: free models may have the room this one lacks
          for (auto& f : s_.providers->free_fallbacks(model.ref()))
            if (std::ranges::find(chain, f) == chain.end()) chain.push_back(f);
        }
        if (m + 1 < chain.size()) {
          events.notice(std::format("{}: request too large for this model; trying another", model.ref()));
        } else {
          // Last model: say how big the request was and name a tuned model with more room.
          auto better = s_.providers->best_tuned(model.ref());
          events.notice(std::format("{}: request too large for this model (about {}K tokens){}", model.ref(),
                                    (request_tokens(work) + 500) / 1000,
                                    better ? std::format("; try `-m {}`", *better) : std::string()));
        }
        break;
      }
      // Never retry once output reached the user; that would duplicate it.
      if (!last.retryable || streamed) return std::unexpected(last);
      if (is_unreachable(last) && attempt >= 1) {
        dead_hosts.insert(model.endpoint.base_url);
        break;
      }
    }
  }
  return std::unexpected(last);
}

// True when the reply's last line announces an action the model has not taken: "Let me ...", "I'll ...",
// "Now I ...", "Next, ...", or a line ending in ':'. Questions to the user never count.
static bool announces_action(const std::string& text) {
  auto lines = str::lines(text);
  std::string last;
  for (auto it = lines.rbegin(); it != lines.rend(); ++it)
    if (auto t = str::trim(*it); !t.empty()) { last = t; break; }
  if (last.empty() || last.back() == '?') return false;
  std::string low;
  for (char c : last) low += char(std::tolower((unsigned char)c));
  for (auto p : {"let me ", "i'll ", "i will ", "now i", "now let", "next, ", "next i", "i'm going to ", "i am going to "})
    if (low.starts_with(p)) return true;
  return last.back() == ':';
}

tool::Output Runner::run_tool(const ToolCallPart& call, const agent::Agent& agent, const Info& session, Events& events,
                              std::set<std::filesystem::path>* read_files, bool track_loop) {
  if (call.name == "tool_search") {
    Json out = Json::object();
    Json names = call.input.value("names", Json::array());
    if (names.is_array() && !names.empty()) {
      for (auto& n : names) {
        if (!n.is_string()) continue;
        if (auto it = full_specs_.find(n.get<std::string>()); it != full_specs_.end()) {
          load_tool(it->first);
          out[it->first] = {{"description", it->second.description}, {"parameters", it->second.parameters}};
        }
      }
    } else {
      for (auto& [name, spec] : full_specs_) out[name] = {{"description", spec.description}, {"parameters", spec.parameters}};
    }
    return {out.dump(2), false, "Tool schemas"};
  }
  auto* t = s_.tools->find(call.name);
  if (!t || !agent.tool_enabled(call.name)) {
    std::string names;  // without the list, models keep guessing
    for (auto* known : s_.tools->all())
      if (agent.tool_enabled(known->name())) names += (names.empty() ? "" : ", ") + known->name();
    return tool::error("unknown or disabled tool: " + call.name + ". Available tools: " + names);
  }
  if (call.input.contains("__invalid_json")) {
    auto bad = call.input["__invalid_json"];
    return tool::error("tool arguments were not valid JSON: " + (bad.is_string() ? bad.get<std::string>() : bad.dump()));
  }

  auto& gate = gate_for(agent);
  if (track_loop) {
    auto sig = call.name + call.input.dump();
    std::lock_guard lock(loop_mu_);
    recent_calls_.push_back(sig);
    if (recent_calls_.size() > 3) recent_calls_.erase(recent_calls_.begin());
    if (recent_calls_.size() == 3 && recent_calls_[0] == sig && recent_calls_[1] == sig &&
        !gate.check({"doom_loop", call.name, "Same " + call.name + " call three times in a row. Continue?"}))
      return tool::error("stopped: identical tool call repeated three times; try a different approach");
  }

  // Plugins may rewrite or refuse the call first.
  const Json schema = t->schema();
  Json input = tool::adapt_input(schema, call.input);
  if (s_.plugins && !s_.plugins->empty()) {
    plugin::ToolBefore before{session.id, call.name, input};
    s_.plugins->tool_before(before);
    if (before.block) return tool::error("blocked by plugin: " + *before.block);
    input = before.input;
  }
  std::string hook_note;  // a PreToolUse hook's additionalContext, added to the result for the model
  if (s_.hooks && s_.hooks->has(hooks::Event::pre_tool_use)) {
    auto o = s_.hooks->run(hooks::Event::pre_tool_use, session.id, call.name, {{"tool_name", call.name}, {"tool_input", input}});
    for (auto& e : o.errors) events.notice("hook: " + e);
    if (o.block) return tool::error("blocked by hook: " + o.reason);
    hook_note = str::trim(o.context);
  }

  tool::Context ctx;
  ctx.root = s_.root;
  ctx.session_id = session.id;
  ctx.gate = &gate;
  ctx.cancel = s_.cancel;
  ctx.read_files = read_files ? read_files : &read_files_;
  ctx.seen = &seen_;
  ctx.todos = &todos_;
  ctx.jobs = &jobs_;
  ctx.tools = s_.tools;
  if (session.parent_id.empty()) ctx.question = s_.question;  // subagents decide for themselves
  if (auto sb = sandbox::from_config(s_.config->raw); sb.enabled)
    ctx.sandbox = [sb, root = s_.root](const std::string& cmd, const std::filesystem::path& cwd) {
      return sandbox::wrap(cmd, root, cwd, sb);
    };
  ctx.switch_agent = [this](const std::string& name, const std::string& mode) {
    pending_agent_ = name;
    if (auto m = permission::parse_mode(mode)) mode_ = *m;
  };
  ctx.subagent = [&, parent = session](const std::string& agent_name, const std::string& prompt) -> Result<std::string> {
    auto* sub = s_.agents->find(agent_name);
    if (!sub || sub->mode == agent::Mode::primary) return fail("no such subagent: " + agent_name);
    auto child = s_.store->create(sub->name, parent.model, parent.id);
    if (!child) return std::unexpected(child.error());
    QuietEvents quiet(events, sub->name);
    return prompt_as_subagent(*child, prompt, quiet);
  };
  // After each write: format (if the project has a formatter set up), then report LSP errors.
  ctx.diagnostics = [this](const std::filesystem::path& p) {
    std::string out;
    if (auto f = format_file(*s_.config, s_.root, p); !f.empty()) out += "\n(formatted with " + f + ")";
    if (s_.lsp) out += s_.lsp->report(p);
    return out;
  };
  ctx.subagent_start = [this, parent = session](const std::string& agent_name, const std::string& prompt) -> Result<std::string> {
    auto* sub = s_.agents->find(agent_name);
    if (!sub || sub->mode == agent::Mode::primary) return fail("no such subagent: " + agent_name);
    auto child = s_.store->create(sub->name, parent.model, parent.id);
    if (!child) return std::unexpected(child.error());
    auto task = std::make_shared<BackgroundTask>();
    auto id = "bg" + std::to_string(tasks_.size() + 1);
    tasks_[id] = task;
    // Its own runner: background work must not share this runner's per-turn state.
    auto services = s_;
    services.question = nullptr;
    task->thread = std::thread([task, services, info = *child, prompt, mode = mode_.load()]() mutable {
      Runner runner(services);
      runner.set_mode(mode);
      Events quiet;
      auto r = runner.prompt(info, prompt, quiet);
      if (services.hooks && services.hooks->has(hooks::Event::subagent_stop)) {
        auto o = services.hooks->run(hooks::Event::subagent_stop, info.id, info.agent,
                                     {{"agent", info.agent}, {"result", r ? *r : r.error().message}});
        for (auto& e : o.errors) quiet.notice("hook: " + e);
      }
      std::lock_guard lock(task->mu);
      task->result = r ? *r : "subagent failed: " + r.error().message;
      task->done = true;
    });
    return id;
  };
  ctx.subagent_result = [this](const std::string& id, bool wait) -> Result<std::string> {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return fail("no background subagent " + id);
    auto task = it->second;
    if (wait && task->thread.joinable()) task->thread.join();
    std::lock_guard lock(task->mu);
    if (!task->done) return std::string("still running");
    return task->result;
  };
  if (s_.lsp) {
    ctx.lsp = [lsp = s_.lsp](const std::string& op, const std::filesystem::path& p, int line, int col) {
      return lsp->query(op, p, line, col);
    };
  }

  if (call.name == "memory" && input.value("action", "") == "search") {
    auto query = str::trim(input.value("text", ""));
    if (query.empty()) return tool::error("text is required for memory search");
    context::Session shared(s_.config->memory_providers, s_.mcp_clients, s_.config->raw.value("redact_secrets", true));
    auto text = shared.retrieve(session, query, &gate);
    if (shared.last_retrieval_failed() && text.empty()) return tool::error("shared memory unavailable");
    return {text.empty() ? std::string("(no shared-memory results)") : text, false, "Shared memory"};
  }

  auto t0 = std::chrono::steady_clock::now();
  log::trace("tool_call", {{"id", call.id}, {"name", call.name}, {"input", call.input}});
  tool::Output out;
  try {
    out = t->run(input, ctx);
  } catch (const std::exception& e) {  // a malformed argument must fail the call, never the whole agent
    out = tool::error(std::string("tool failed: ") + e.what() + "; check the arguments against the tool's schema");
  }
  if (full_specs_.contains(call.name)) load_tool(call.name);  // used without loading: keep it at hand
  if (call.name == "bash" && input.value("background", false))
    for (auto job : {"bash_output", "bash_input", "bash_kill"}) load_tool(job);
  if (out.is_error)
    if (auto why = tool::missing_params(schema, input); !why.empty()) out.text = why + "\n" + out.text;
  if (s_.plugins && !s_.plugins->empty()) {
    plugin::ToolAfter after{session.id, call.name, input, out.text, out.is_error};
    s_.plugins->tool_after(after);
    out.text = after.output;
    s_.plugins->event("tool.end", {{"session", session.id}, {"tool", call.name}, {"title", out.title}, {"is_error", out.is_error}});
  }
  if (s_.hooks && s_.hooks->has(hooks::Event::post_tool_use)) {
    auto o = s_.hooks->run(hooks::Event::post_tool_use, session.id, call.name,
                           {{"tool_name", call.name}, {"tool_input", input},
                            {"tool_response", {{"output", out.text}, {"is_error", out.is_error}}}});
    for (auto& e : o.errors) events.notice("hook: " + e);
    if (o.block) out.text += "\n\nHook feedback: " + o.reason;  // shown to the model so it can react
  }
  if (!hook_note.empty()) out.text += "\n\n" + hook_note;
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  if (!out.is_error && call.name == "memory" && input.value("action", "") == "add") {
    context::Session shared(s_.config->memory_providers, s_.mcp_clients, s_.config->raw.value("redact_secrets", true));
    if (shared.remember(session, input.value("text", ""), &gate)) out.text += "\nAlso saved to shared memory.";
  }
  if (log::enabled(log::Cat::tool)) {
    auto preview = out.text.substr(0, 160);
    std::ranges::replace(preview, '\n', ' ');
    log::debug(log::Cat::tool, "{} {} -> {}{} ({}ms)", call.name, call.input.dump().substr(0, 200),
               out.is_error ? "error: " : "", preview, ms);
  }
  log::trace("tool_result", {{"id", call.id}, {"is_error", out.is_error}, {"ms", ms}, {"output", out.text}});
  if (out.title.empty()) out.title = call.name;
  if (s_.config->raw.value("redact_secrets", true))
    if (int n = redact_secrets(out.text); n > 0) log::debug(log::Cat::tool, "redacted {} secret(s) from {} output", n, call.name);
  return out;
}

Result<Runner::ContextReport> Runner::context_report(const Info& session, const std::optional<std::string>& model_ref) {
  auto* agent = s_.agents->find(session.agent);
  if (!agent) return fail("unknown agent: " + session.agent);
  auto model = pick_model(session, *agent, model_ref);
  if (!model) return std::unexpected(model.error());
  auto history = s_.store->messages(session.id);
  if (!history) return std::unexpected(history.error());
  ContextReport r;
  r.model = model->ref();
  auto ctx_cfg = ContextSettings::resolve(s_.config->raw.value("context", Json::object()), model->model.context_options);
  r.window = ctx_cfg.limit > 0 ? std::min(ctx_cfg.limit, model->model.context) : model->model.context;
  r.system = int64_t(system_prompt(*agent, *s_.config, s_.root, model->ref(), s_.cwd).size() / 4);
  for (auto* t : s_.tools->all())
    if (agent->tool_enabled(t->name()) && model_allows_tool(model->model.tools, t->name())) {
      auto spec = t->spec();
      r.tools += int64_t((spec.name.size() + spec.description.size() + spec.parameters.dump().size()) / 4);
      ++r.tool_count;
    }
  r.messages = estimate_tokens(*history);
  r.message_count = history->size();
  for (auto& m : *history)
    for (auto& p : m.parts)
      if (auto* tr = std::get_if<ToolResultPart>(&p)) r.tool_outputs += int64_t(tr->output.size() / 4);
  return r;
}

Result<std::string> Runner::prompt(Info& session, const std::string& input_text, Events& events, const PromptOptions& opts) {
  auto* agent = s_.agents->find(session.agent);
  if (!agent) return fail("unknown agent: " + session.agent);
  last_session_ = session;
  auto model = pick_model(session, *agent, opts.model);
  if (!model) return std::unexpected(model.error());
  if (s_.config->tuned_only && !model->model.tuned && !model->provider.keyless)
    events.notice(model->ref() + " is not tuned for shaman yet, so it may waste tokens or fail" +
                  (s_.providers->best_tuned() ? "; tuned: " + *s_.providers->best_tuned() + " (shaman models)" : ""));

  auto history = s_.store->messages(session.id);
  if (!history) return std::unexpected(history.error());
  auto messages = std::move(*history);
  // Files read or written earlier in this session still count as read after `shaman -c`.
  for (auto& m : messages)
    for (auto& c : m.tool_calls())
      if (c.name == "read" || c.name == "write" || c.name == "edit" || c.name == "multiedit")
        if (auto* t = s_.tools->find(c.name))
          if (auto f = tool::adapt_input(t->schema(), c.input).value("filePath", ""); !f.empty()) read_files_.insert(paths::resolve(s_.root, f));

  // Hooks may reject the prompt or add context to it; SessionStart runs on a session's first turn.
  std::string hook_context;
  if (s_.hooks && session.parent_id.empty()) {
    if (messages.empty() && s_.hooks->has(hooks::Event::session_start)) {
      auto o = s_.hooks->run(hooks::Event::session_start, session.id, "startup", {{"source", "startup"}});
      for (auto& e : o.errors) events.notice("hook: " + e);
      if (!o.message.empty()) events.notice(std::string(str::trim(o.message)));
      hook_context += o.context;
    }
    if (s_.hooks->has(hooks::Event::user_prompt_submit)) {
      auto o = s_.hooks->run(hooks::Event::user_prompt_submit, session.id, "", {{"prompt", input_text}});
      for (auto& e : o.errors) events.notice("hook: " + e);
      if (o.block) return fail("prompt blocked by hook: " + o.reason);
      if (!o.message.empty()) events.notice(std::string(str::trim(o.message)));
      hook_context += o.context;
    }
  }

  if (s_.config->snapshot && session.parent_id.empty()) {
    while (session.snapshots.size() < session.turn_starts.size()) session.snapshots.push_back("");
    if (auto tree = snapshot_for(s_.root).track()) session.snapshots.push_back(*tree);
  }
  std::string text = input_text;
  if (s_.plugins && !s_.plugins->empty()) s_.plugins->chat_message(session.id, text);
  if (session.title.empty()) session.title = make_title(text);

  if (!hook_context.empty()) text += "\n\n<hook-context>\n" + str::trim(hook_context) + "\n</hook-context>";
  context::Session shared_memory(s_.config->memory_providers, s_.mcp_clients, s_.config->raw.value("redact_secrets", true));
  auto usage_before = session.usage;
  std::string memory_query = session.title;
  auto add_memory_query = [&](std::string_view t) {
    auto text = str::trim(std::string(t));
    if (text.empty() || memory_query.find(text) != std::string::npos) return;
    if (!memory_query.empty()) memory_query += "\n";
    memory_query += text;
  };
  {
    std::vector<std::string> recent_users;
    for (auto it = messages.rbegin(); it != messages.rend() && recent_users.size() < 3; ++it)
      if (it->role == Role::user) recent_users.push_back(it->text());
    std::reverse(recent_users.begin(), recent_users.end());
    for (auto& t : recent_users) add_memory_query(t);
  }
  add_memory_query(input_text);
  auto shared_text = shared_memory.retrieve(session, memory_query, &gate_for(*agent));
  if (shared_memory.last_retrieval_failed() && shared_text.empty()) events.notice("shared memory unavailable; continuing locally");
  std::optional<Message> external_memory;
  if (!shared_text.empty()) {
    external_memory = Message::user(shared_text);
    events.notice("shared memory retrieved");
  }
  auto composed = compose(text, opts.attachments, s_.root);
  for (auto& w : composed.warnings) events.notice(w);
  for (auto& f : composed.files) read_files_.insert(f);
  auto user = std::move(composed.message);
  if (session.parent_id.empty()) {
    session.turn_starts.push_back(messages.size());
    // Keep turns and snapshots aligned; a turn without a snapshot gets an empty marker.
    while (session.snapshots.size() < session.turn_starts.size()) session.snapshots.push_back("");
  }
  if (user.has_images() && !model->model.vision)
    events.notice(model->ref() + " may not support images");
  messages.push_back(user);
  size_t external_insert_at = messages.size() - 1;
  s_.store->append(session.id, user);
  s_.store->save(session);

  std::set<std::string> active_bundles;
  constexpr size_t kFewTools = 8;  // a small MCP server's tools are sent as they are
  if (s_.config->tool_routing == "soft") {
    std::string bundle_text = memory_query + "\n" + text;
    for (auto& f : composed.files) bundle_text += "\n" + f.generic_string();
    active_bundles = bundles_for_prompt(bundle_text);
  }

  ChatRequest req;
  req.cancel = s_.cancel;
  req.cache_key = session.id;
  // System prompt and tools come from the agent; plan_exit can hand the turn over to another agent.
  auto configure = [&] {
    req.system = system_prompt(*agent, *s_.config, s_.root, model->ref(), s_.cwd);
    if (!session.goal.empty())
      req.system += "\n\nCurrent goal (set by the user with /goal): " + session.goal +
                    "\nKeep working until it is fully achieved and verified (build, tests, running it). When it is, end your "
                    "reply with a line containing exactly: GOAL COMPLETE";
    if (s_.plugins && !s_.plugins->empty()) s_.plugins->chat_system(agent->name, req.system);
    req.temperature = agent->temperature;
    req.reasoning_effort = !agent->reasoning_effort.empty() ? agent->reasoning_effort
                                                              : s_.config->raw.value("reasoning_effort", std::string());
    req.tools.clear();
    full_specs_.clear();
    const bool routing = s_.config->tool_routing == "soft" && !s_.config->defer_tools;
    std::vector<ToolSpec> offered, loaded;
    size_t unknown = 0;  // tools of MCP servers no bundle knows
    for (auto* t : s_.tools->all())
      if (agent->tool_enabled(t->name()) && model_allows_tool(model->model.tools, t->name()) &&
          (t->name() != "plan_exit" || agent->name == "plan")) {
        offered.push_back(t->spec());
        if (model->model.id.find("gpt-oss") != std::string::npos)
          offered.back().parameters = tool::path_schema(std::move(offered.back().parameters));
        unknown += tool_bundle(offered.back()) == ToolBundle::unknown;
      }
    for (auto& spec : offered) {
      auto bundle = tool_bundle(spec);
      bool asked = model->model.tools.is_object() && model->model.tools.contains(spec.name);  // named in the model's settings
      if (routing && loaded_tools_.contains(spec.name)) loaded.push_back(spec);
      else if (routing ? asked || bundle == ToolBundle::core || active_bundles.contains(bundle_name(bundle)) ||
                             (bundle == ToolBundle::unknown && unknown <= kFewTools) ||
                             (spec.name == "question" && s_.question && session.parent_id.empty())
                       : !s_.config->defer_tools)
        req.tools.push_back(spec);
      else {
        full_specs_[spec.name] = spec;
        if (!routing)
          req.tools.push_back({spec.name, "Call tool_search with this name to load its full schema before using it.",
                               Json{{"type", "object"}}});
      }
    }
    if (!full_specs_.empty())
      req.tools.push_back({"tool_search", routing ? deferred_list(full_specs_)
                                                  : "Load the full JSON schemas of tools by name. Call this before calling a tool whose arguments you do not know.",
                           Json{{"type", "object"},
                                {"properties", {{"names", {{"type", "array"}, {"items", {{"type", "string"}}}}}}},
                                {"required", Json::array({"names"})}}});
    req.tools.insert(req.tools.end(), loaded.begin(), loaded.end());  // last, so the cached prefix stays the same
    tools_changed_ = false;
  };
  configure();
  if (s_.plugins && !s_.plugins->empty())
    s_.plugins->event("prompt", {{"session", session.id}, {"agent", agent->name}, {"model", model->ref()}, {"text", text}});

  // Context budget: the model's window, optionally capped ("limit") to keep requests small and cheap.
  auto ctx_cfg = ContextSettings::resolve(s_.config->raw.value("context", Json::object()), model->model.context_options);
  const int64_t window = ctx_cfg.limit > 0 ? std::min(ctx_cfg.limit, model->model.context) : model->model.context;

  std::string final_text;
  int goal_checks = 0, stop_blocks = 0, stall_nudges = 0;
  int cut_replies = 0;  // in a row
  const int max_goal_checks = int(s_.config->raw.value("goal_max_rounds", 5));
  for (int step = 1; step <= agent->max_steps; ++step) {
    if (tools_changed_) configure();
    log::debug(log::Cat::session, "{} step {} ({} messages, model {})", session.id, step, messages.size(), model->ref());
    req.messages = messages;
    if (estimate_tokens(req.messages) > int64_t(double(window) * ctx_cfg.prune_at))
      if (int n = prune_old_outputs(req.messages, ctx_cfg.keep_tool_outputs); n > 0)
        log::debug(log::Cat::session, "pruned {} old tool outputs from the request", n);
    if (external_memory && external_insert_at < req.messages.size())
      req.messages.insert(req.messages.begin() + long(external_insert_at), *external_memory);
    auto turn = complete(*model, req, events);
    if (!turn) {
      s_.store->save(session);
      if (s_.plugins) s_.plugins->event("error", {{"session", session.id}, {"message", turn.error().message}});
      return std::unexpected(turn.error());
    }
    messages.push_back(turn->message);
    s_.store->append(session.id, turn->message);
    session.model = model->ref();
    session.usage.input += turn->usage.input;
    session.usage.output += turn->usage.output;
    session.usage.cache_read += turn->usage.cache_read;
    int64_t cached = std::min(turn->usage.cache_read, turn->usage.input);
    int64_t billable = turn->usage.input - cached;
    double cache_price = model->model.cost_cache_read > 0 ? model->model.cost_cache_read : model->model.cost_input / 10.0;
    session.cost += (billable * model->model.cost_input + cached * cache_price +
                     turn->usage.output * model->model.cost_output) / 1e6;
    session.updated = now_ms();
    events.step_end(step, turn->usage, model->ref());
    final_text = turn->message.text();

    auto calls = turn->message.tool_calls();
    // A reply that hit the output limit is not finished, even when it looks like it: the call it was writing is lost.
    const bool cut = turn->finish == Finish::length;
    if (!cut) cut_replies = 0;
    else if (++cut_replies > 3) {
      s_.store->save(session);
      return fail(std::format("{} hit its output limit {} times in a row; raise \"maxTokens\" for this model or ask for smaller steps",
                              model->ref(), cut_replies));
    }
    if (cut) events.notice(std::format("reply cut off at the output limit ({} tokens); continuing ({}/3)", turn->usage.output, cut_replies));
    if (cut && calls.empty()) {
      auto nudge = Message::user("Your reply was cut off at the output limit, so anything after it is lost. Continue from there. "
                                 "If you were writing a file, write it in smaller parts: the first part with write, then add each next part with edit.");
      messages.push_back(nudge);
      s_.store->append(session.id, nudge);
      continue;
    }
    if (calls.empty()) {
      if (s_.hooks && session.parent_id.empty() && stop_blocks < 3 && s_.hooks->has(hooks::Event::stop)) {
        auto o = s_.hooks->run(hooks::Event::stop, session.id, "",
                               {{"last_assistant_message", final_text}, {"stop_hook_active", stop_blocks > 0}});
        for (auto& e : o.errors) events.notice("hook: " + e);
        if (o.block) {
          ++stop_blocks;
          events.notice("stop hook: " + o.reason + " (continuing)");
          auto nudge = Message::user("A Stop hook says the work is not finished:\n" + o.reason + "\nAddress this before finishing.");
          messages.push_back(nudge);
          s_.store->append(session.id, nudge);
          continue;
        }
      }
      // Free models often announce a step ("Let me run the tests.") and end the turn without doing it.
      // Nudge once or twice instead of stopping (config "autoContinue": false turns this off).
      // An empty reply right after tool results is the same stall, without the announcement.
      bool empty_after_tools = str::trim(final_text).empty() && step > 1;
      if (s_.config->raw.value("autoContinue", true) && stall_nudges < 2 && (announces_action(final_text) || empty_after_tools)) {
        ++stall_nudges;
        events.notice(std::format("model stopped before doing what it said; continuing ({}/2)", stall_nudges));
        auto nudge = Message::user("Continue: do what you just said, using the tools.");
        messages.push_back(nudge);
        s_.store->append(session.id, nudge);
        continue;
      }
      if (session.goal.empty()) break;
      auto lines = str::lines(final_text);  // must stand alone on a line, not be quoted inside a sentence
      if (std::ranges::any_of(lines, [](const std::string& l) { return str::trim(l) == "GOAL COMPLETE"; })) {
        events.notice("goal complete: " + session.goal);
        session.goal.clear();
        break;
      }
      if (++goal_checks > max_goal_checks) {
        events.notice(std::format("goal not reached after {} checks; stopping (it stays set; say 'continue')", max_goal_checks));
        break;
      }
      events.notice(std::format("goal check {}/{}: continuing", goal_checks, max_goal_checks));
      auto nudge = Message::user("Goal check: is the goal fully achieved and verified? If yes, summarise and end with GOAL COMPLETE. "
                                 "If not, keep working on what remains.");
      messages.push_back(nudge);
      s_.store->append(session.id, nudge);
      continue;
    }

    Message results{Role::user, {}};
    auto finish_tool = [&](const ToolCallPart& call, tool::Output out) {
      if (ctx_cfg.max_tool_output > 0 && out.text.size() > ctx_cfg.max_tool_output) {  // keep the start and the end
        size_t half = ctx_cfg.max_tool_output / 2;
        out.text = out.text.substr(0, half) + std::format("\n\n[... {} characters cut (context.maxToolOutput) ...]\n\n",
                                                           out.text.size() - 2 * half) + out.text.substr(out.text.size() - half);
      }
      events.tool_end(call, out);
      results.parts.push_back(ToolResultPart{call.id, call.name, out.text, out.is_error, out.title, out.images, out.diff});
    };
    bool can_parallel = s_.config->raw.value("parallelTools", true) && !s_.hooks && (!s_.plugins || s_.plugins->empty());
    for (size_t i = 0; i < calls.size();) {
      size_t n = 1;
      if (can_parallel && parallel_safe(calls[i].name))
        while (i + n < calls.size() && n < 8 && parallel_safe(calls[i + n].name)) ++n;
      if (n > 1) {
        gate_for(*agent);  // prewarm: permission gates must not be created from several threads
        std::vector<tool::Output> outs(n);
        std::vector<std::set<std::filesystem::path>> files(n);
        std::vector<std::thread> threads;
        for (size_t j = 0; j < n; ++j) {
          events.tool_start(calls[i + j]);
          threads.emplace_back([&, j] { outs[j] = run_tool(calls[i + j], *agent, session, events, &files[j], false); });
        }
        for (auto& t : threads) t.join();
        for (size_t j = 0; j < n; ++j) {
          read_files_.insert(files[j].begin(), files[j].end());
          finish_tool(calls[i + j], std::move(outs[j]));
        }
      } else {
        auto& call = calls[i];
        if (s_.cancel && s_.cancel->load())
          results.parts.push_back(ToolResultPart{call.id, call.name, "cancelled by user", true});
        else {
          events.tool_start(call);
          finish_tool(call, cut && call.input.contains("__invalid_json")
                                ? tool::error("this call was cut off at the output limit and did not run. Use smaller parts: the first part of a "
                                              "file with write, then add each next part with edit")
                                : run_tool(call, *agent, session, events));
        }
      }
      i += n;
    }
    messages.push_back(results);
    s_.store->append(session.id, results);
    if (s_.cancel && s_.cancel->load()) break;
    if (pending_agent_) {  // plan approved: carry on as the build agent
      if (auto* next = s_.agents->find(*pending_agent_)) {
        events.notice("plan approved; switching to " + next->name);
        session.agent = next->name;
        agent = next;
        configure();
      }
      pending_agent_.reset();
    }

    // Compact before the next step if the *whole next request* is near the window,
    // not merely the last response (which can be tiny after a long tool loop).
    ChatRequest next = req;
    next.messages = messages;
    if (request_tokens(next) > int64_t(double(window) * ctx_cfg.compact_at)) {
      s_.store->save(session);
      if (auto r = compact(session, events); !r) events.notice("compaction failed: " + r.error().message);
      auto reloaded = s_.store->messages(session.id);
      if (reloaded) messages = std::move(*reloaded);
    }
    if (step == agent->max_steps) events.notice(std::format("stopped after {} steps (agent max_steps)", step));
  }
  s_.store->save(session);
  last_session_ = session;
  if (session.parent_id.empty() && !final_text.empty() && !(s_.cancel && s_.cancel->load())) {
    auto seed = session.id + ":" + std::to_string(session.turn_starts.empty() ? 0 : session.turn_starts.size() - 1);
    llm::Usage delta{session.usage.input - usage_before.input, session.usage.output - usage_before.output,
                     session.usage.cache_read - usage_before.cache_read, session.usage.reasoning - usage_before.reasoning};
    if (shared_memory.capture_enabled() &&
        !shared_memory.capture(session, input_text, final_text, seed, &gate_for(*agent), &delta, model->ref()))
      events.notice("shared memory capture failed; turn saved locally");
  }
  if (s_.plugins)
    s_.plugins->event("idle", {{"session", session.id}, {"text", final_text}, {"cost", session.cost},
                               {"input_tokens", session.usage.input}, {"output_tokens", session.usage.output}});
  return final_text;
}

Result<std::string> Runner::prompt_as_subagent(Info& child, const std::string& text, Events& events) {
  auto r = prompt(child, text, events);
  if (s_.hooks && s_.hooks->has(hooks::Event::subagent_stop)) {
    auto o = s_.hooks->run(hooks::Event::subagent_stop, child.id, child.agent,
                           {{"agent", child.agent}, {"result", r ? *r : r.error().message}});
    for (auto& e : o.errors) events.notice("hook: " + e);
  }
  return r;
}

Result<void> Runner::compact(Info& session, Events& events) {
  auto messages = s_.store->messages(session.id);
  if (!messages) return std::unexpected(messages.error());
  if (messages->size() < 2) return {};
  auto model = s_.providers->resolve(session.model);
  if (!model) model = s_.providers->default_model();
  if (!model) return std::unexpected(model.error());

  events.notice("compacting conversation...");
  std::string hook_context;
  if (s_.hooks && s_.hooks->has(hooks::Event::pre_compact)) {
    auto o = s_.hooks->run(hooks::Event::pre_compact, session.id, "compact", {{"messages", messages->size()}});
    for (auto& e : o.errors) events.notice("hook: " + e);
    if (o.block) return fail("compaction blocked by hook: " + o.reason);
    hook_context = o.context;
  }
  ChatRequest req;
  req.system = std::string(agent::prompts::compaction);
  req.messages = *messages;
  req.messages.push_back(Message::user(hook_context.empty()
                                          ? "Summarise the conversation above as instructed."
                                          : "Summarise the conversation above as instructed.\n<hook-context>\n" + str::trim(hook_context) + "\n</hook-context>"));
  req.cancel = s_.cancel;
  class Sink final : public Events {} sink;
  auto turn = complete(*model, req, sink);
  if (!turn) return std::unexpected(turn.error());
  auto summary = turn->message.text();
  if (summary.empty()) return fail("empty summary");
  log::debug(log::Cat::session, "compacted {} messages into {} chars", messages->size(), summary.size());
  session.turn_starts.clear();  // history before the summary can no longer be reverted to
  session.snapshots.clear();
  return s_.store->replace_messages(session.id, {Message::user("Summary of the conversation so far:\n\n" + summary)});
}

std::vector<Runner::UserTurn> Runner::turns(const Info& session) const {
  std::vector<UserTurn> out;
  auto ms = s_.store->messages(session.id);
  if (!ms) return out;
  for (size_t i = 0; i < session.turn_starts.size(); ++i) {
    auto idx = session.turn_starts[i];
    out.push_back({i, idx < ms->size() ? (*ms)[idx].text() : ""});
  }
  return out;
}

Result<std::string> Runner::revert(Info& session, size_t n) {
  if (n >= session.turn_starts.size()) return fail("no such turn");
  auto ms = s_.store->messages(session.id);
  if (!ms) return std::unexpected(ms.error());
  auto cut = session.turn_starts[n];
  auto text = cut < ms->size() ? (*ms)[cut].text() : "";
  session.redo_messages = *ms;
  session.redo_snapshots = session.snapshots;
  session.redo_turn_starts = session.turn_starts;
  session.redo_files.clear();
  if (auto snap = snapshot_for(s_.root).track()) session.redo_files = *snap;
  std::string files = "files unchanged (no snapshot for that turn)";
  if (n < session.snapshots.size() && !session.snapshots[n].empty()) {
    auto snap = snapshot_for(s_.root);
    auto changed = snap.diff(session.snapshots[n]);
    if (auto r = snap.restore(session.snapshots[n]); !r) return std::unexpected(r.error());
    files = changed.empty() ? "no file changes since then" : "restored files:\n" + changed;
  }
  ms->resize(std::min(cut, ms->size()));
  if (auto r = s_.store->replace_messages(session.id, *ms); !r) return std::unexpected(r.error());
  session.turn_starts.resize(n);
  session.snapshots.resize(std::min(session.snapshots.size(), n));
  session.updated = now_ms();
  s_.store->save(session);
  read_files_.clear();
  log::debug(log::Cat::session, "reverted {} to turn {} ({})", session.id, n, files);
  return text;
}

Result<std::string> Runner::run_subagent(const Info& parent, const std::string& agent_name, const std::string& prompt, Events& events) {
  auto* sub = s_.agents->find(agent_name);
  if (!sub || sub->mode == agent::Mode::primary) return fail("no such subagent: " + agent_name);
  auto child = s_.store->create(sub->name, parent.model, parent.id);
  if (!child) return std::unexpected(child.error());
  QuietEvents quiet(events, sub->name);
  return prompt_as_subagent(*child, prompt, quiet);
}

Result<std::string> Runner::redo(Info& session) {
  if (!session.redo_messages.empty()) {
  if (auto r = s_.store->replace_messages(session.id, session.redo_messages); !r) return std::unexpected(r.error());
  std::string files = "files unchanged";
  if (!session.redo_files.empty()) {
    auto snap = snapshot_for(s_.root);
    auto changed = snap.diff(session.redo_files);
    if (auto r = snap.restore(session.redo_files); !r) return std::unexpected(r.error());
    files = changed.empty() ? "no file changes to redo" : "restored files:\n" + changed;
  }
  session.turn_starts = session.redo_turn_starts;
  session.snapshots = session.redo_snapshots;
  session.redo_messages.clear();
  session.redo_snapshots.clear();
  session.redo_turn_starts.clear();
  session.redo_files.clear();
  session.updated = now_ms();
  s_.store->save(session);
  read_files_.clear();
  return "restored reverted turn; " + files;
  }
  if (session.redo_files.empty()) return fail("nothing to redo");
  auto snap = snapshot_for(s_.root);
  auto changed = snap.diff(session.redo_files);
  if (auto r = snap.restore(session.redo_files); !r) return std::unexpected(r.error());
  session.redo_files.clear();
  session.updated = now_ms();
  s_.store->save(session);
  read_files_.clear();
  return changed.empty() ? std::string("no file changes to redo") : changed;
}

Result<Info> Runner::fork(const Info& session, size_t n) {
  auto ms = s_.store->messages(session.id);
  if (!ms) return std::unexpected(ms.error());
  size_t cut = n < session.turn_starts.size() ? session.turn_starts[n] : ms->size();
  ms->resize(std::min(cut, ms->size()));
  auto info = s_.store->create(session.agent, session.model);
  if (!info) return info;
  info->title = (session.title.empty() ? session.id : session.title) + " (fork)";
  info->turn_starts.assign(session.turn_starts.begin(), session.turn_starts.begin() + long(std::min(n, session.turn_starts.size())));
  info->snapshots.assign(info->turn_starts.size(), "");  // files are shared with the original; no snapshots to restore
  if (auto r = s_.store->replace_messages(info->id, *ms); !r) return std::unexpected(r.error());
  s_.store->save(*info);
  return info;
}

Result<std::string> Runner::undo(Info& session) {
  while (!session.snapshots.empty() && session.snapshots.back().empty()) session.snapshots.pop_back();
  if (session.snapshots.empty()) return fail("nothing to undo");
  auto tree = session.snapshots.back();
  auto snap = snapshot_for(s_.root);
  auto changed = snap.diff(tree);
  session.redo_files.clear();
  session.redo_messages.clear();
  session.redo_snapshots.clear();
  session.redo_turn_starts.clear();
  if (auto current = snapshot_for(s_.root).track()) session.redo_files = *current;
  if (auto r = snap.restore(tree); !r) return std::unexpected(r.error());
  session.snapshots.pop_back();
  session.updated = now_ms();
  s_.store->save(session);
  read_files_.clear();
  return changed.empty() ? std::string("no file changes to undo") : changed;
}

}  // namespace shaman::session
