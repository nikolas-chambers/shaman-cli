#include "shaman/server/server.hpp"

#include "shaman/update/update.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iostream>
#include <list>
#include <regex>
#include <thread>

#include "shaman/command/command.hpp"
#include "shaman/core/paths.hpp"
#include "shaman/session/archive.hpp"
#include <fstream>
#include "shaman/core/id.hpp"
#include "shaman/core/log.hpp"
#include "shaman/core/net.hpp"
#include "shaman/core/strings.hpp"
#include "shaman/version.hpp"
#include "shaman/update/update.hpp"

namespace shaman::embedded {
extern const std::string_view web_index;
}

namespace shaman::server {
namespace {

using namespace std::chrono_literals;

// Pending permission questions, answered via POST /permission/:id.
struct Pending {
  std::mutex mu;
  std::condition_variable cv;
  std::map<std::string, std::optional<permission::Reply>> replies;
  std::map<std::string, std::optional<std::string>> answers;
};

// Global event bus for GET /event subscribers.
struct Bus {
  std::mutex mu;
  std::list<net::Connection*> subscribers;
  void publish(const std::string& type, const Json& data) {
    std::lock_guard lock(mu);
    auto payload = data.dump();
    for (auto it = subscribers.begin(); it != subscribers.end();)
      it = (*it)->sse(type, payload) ? std::next(it) : subscribers.erase(it);
  }
};

// /config is useful for debugging but must never hand out credentials.
Json redacted_config(Json v, bool in_env = false) {
  if (v.is_array()) {
    for (auto& item : v) item = redacted_config(std::move(item), in_env);
    return v;
  }
  if (!v.is_object()) return v;
  for (auto& [key, value] : v.items()) {
    std::string lower = key;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    bool sensitive = lower.find("apikey") != std::string::npos || lower.find("api_key") != std::string::npos ||
                     lower.find("token") != std::string::npos || lower.find("secret") != std::string::npos ||
                     lower.find("password") != std::string::npos || lower.find("authorization") != std::string::npos ||
                     lower.find("cookie") != std::string::npos;
    if ((sensitive || in_env) && value.is_string() && !value.get<std::string>().empty())
      value = "[redacted]";
    else
      value = redacted_config(std::move(value), in_env || lower == "environment" || lower == "env");
  }
  return v;
}

bool token_equal(std::string_view a, std::string_view b) {
  size_t diff = a.size() ^ b.size();
  size_t n = std::max(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    unsigned char ca = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
    unsigned char cb = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
    diff |= ca ^ cb;
  }
  return diff == 0;
}

bool loopback_host_header(std::string_view hv) {
  auto host = str::lower(str::trim(hv));
  if (host.empty()) return true;  // HTTP/1.0 clients may omit Host
  if (host.starts_with("[::1]")) return true;
  auto colon = host.rfind(':');
  if (colon != std::string::npos && host.find(']') == std::string::npos) host = host.substr(0, colon);
  return host == "127.0.0.1" || host == "localhost" || host == "::1";
}

// Per-session runtime: one Runner (keeps read files, todos, "always" grants) and a cancel flag.
struct Live {
  std::mutex busy;
  std::atomic<bool> cancel{false};
  std::unique_ptr<session::Runner> runner;
};

class StreamEvents final : public session::Events {
 public:
  StreamEvents(net::Connection& c, Bus& bus, std::string sid) : c_(c), bus_(bus), sid_(std::move(sid)) {}
  void emit(const std::string& type, Json data) {
    data["session"] = sid_;
    {
      std::lock_guard lock(write_mu_);
      if (open_) open_ = c_.sse(type, data.dump());
    }
    bus_.publish(type, data);
  }
  // SSE comment line; keeps phones and proxies from timing out while a tool runs quietly.
  void ping() {
    std::lock_guard lock(write_mu_);
    if (open_) open_ = c_.write(": ping\n\n");
  }
  void text(std::string_view t) override { emit("text", {{"text", t}}); }
  void reasoning(std::string_view t) override { emit("reasoning", {{"text", t}}); }
  void tool_start(const llm::ToolCallPart& c) override { emit("tool_start", {{"id", c.id}, {"name", c.name}, {"input", c.input}}); }
  void tool_end(const llm::ToolCallPart& c, const tool::Output& o) override {
    Json j = {{"id", c.id}, {"name", c.name}, {"title", o.title}, {"is_error", o.is_error}, {"output", o.text}};
    if (!o.diff.empty()) j["diff"] = o.diff;
    for (auto& i : o.images) j["images"].push_back({{"media_type", i.media_type}, {"data", i.data}});  // as in saved history
    emit("tool_end", j);
  }
  void step_end(int step, const llm::Usage& u, const std::string& model) override {
    emit("step", {{"step", step}, {"model", model}, {"input_tokens", u.input}, {"output_tokens", u.output}});
  }
  void notice(std::string_view n) override { emit("notice", {{"text", n}}); }

 private:
  net::Connection& c_;
  Bus& bus_;
  std::string sid_;
  std::mutex write_mu_;
  bool open_ = true;
};

class Server {
 public:
  Server(cli::App& app, const Options& opts) : app_(app), opts_(opts) {}

  int run() {
    std::thread([this, enabled = app_.config.raw.value("update_check", true)] {
      auto v = update::newer_version(enabled);
      std::lock_guard lock(mu_);
      update_ = v.value_or("");
    }).detach();
    auto l = net::Listener::bind(opts_.host, opts_.port);
    if (!l) return std::cerr << "error: " << l.error().message << "\n", 1;
    auto url = std::format("http://{}:{}", opts_.host, (*l)->port());
    std::cout << "shaman server listening on " << url << std::endl;
    if (opts_.on_listen) opts_.on_listen(url);
    while (true) {
      auto conn = (*l)->accept();
      if (!conn) continue;
      if (active_ >= kMaxConnections) {  // a flood must not exhaust threads; well-behaved clients retry
        conn->json(503, R"({"error":"server busy"})");
        continue;
      }
      ++active_;
      std::thread([this, c = std::shared_ptr<net::Connection>(std::move(conn))] {
        handle(*c);
        --active_;
      }).detach();
    }
  }

 private:
  Live& live(const std::string& id, std::atomic<bool>** cancel_out = nullptr) {
    std::lock_guard lock(mu_);
    auto& l = sessions_[id];
    if (!l) {
      l = std::make_unique<Live>();
      auto asker = [this, id](const permission::Request& r) { return ask(id, r); };
      auto question = [this, id](const tool::Question& q) { return ask_question(id, q); };
      auto services = app_.services(asker, &l->cancel, opts_.allow_all, question);
      l->runner = std::make_unique<session::Runner>(services);
    }
    if (cancel_out) *cancel_out = &l->cancel;
    return *l;
  }

  bool busy(const std::string& id) {
    std::lock_guard lock(mu_);
    auto it = sessions_.find(id);
    if (it == sessions_.end()) return false;
    std::unique_lock b(it->second->busy, std::try_to_lock);
    return !b.owns_lock();
  }

  // Prompts go to the stream of the request running that session's turn (and the bus), whichever
  // thread asks: parallel tools ask from worker threads.
  void to_session(const std::string& session, const std::string& type, const Json& ev) {
    std::lock_guard lock(streams_mu_);
    if (auto it = streams_.find(session); it != streams_.end()) it->second->emit(type, ev);
    else bus_.publish(type, ev);
  }

  permission::Reply ask(const std::string& session, const permission::Request& r) {
    auto id = make_id("per");
    {
      std::lock_guard lock(pending_.mu);
      pending_.replies[id] = std::nullopt;
    }
    Json ev = {{"id", id}, {"session", session}, {"permission", r.permission}, {"subject", r.subject}, {"title", r.title}};
    to_session(session, "permission", ev);
    std::unique_lock lock(pending_.mu);
    bool answered = pending_.cv.wait_for(lock, 10min, [&] { return pending_.replies[id].has_value(); });
    auto reply = answered ? *pending_.replies[id] : permission::Reply::reject;
    pending_.replies.erase(id);
    return reply;
  }

  Result<std::string> ask_question(const std::string& session, const tool::Question& q) {
    auto id = make_id("qst");
    {
      std::lock_guard lock(pending_.mu);
      pending_.answers[id] = std::nullopt;
    }
    Json ev = {{"id", id}, {"session", session}, {"question", q.question}, {"options", q.options}, {"multiple", q.multiple}};
    to_session(session, "question", ev);
    std::unique_lock lock(pending_.mu);
    bool answered = pending_.cv.wait_for(lock, 30min, [&] { return pending_.answers[id].has_value(); });
    auto answer = answered ? *pending_.answers[id] : std::string();
    pending_.answers.erase(id);
    if (answer.empty()) return fail("the user did not answer; make a sensible choice and continue");
    return answer;
  }

  void handle(net::Connection& c) {
    auto req = c.read_request();
    if (!req) return;
    log::debug(log::Cat::http, "server {} {}", req->method, req->path);
    // Without a token, only loopback Host headers are served (blocks DNS rebinding). With a token the
    // bearer check below protects the API, so LAN addresses (--pair, --host 0.0.0.0) must get through.
    if (opts_.token.empty() && !loopback_host_header(req->header("host"))) {
      c.json(403, R"({"error":"forbidden host"})");
      return;
    }
    if (req->method == "OPTIONS") {
      c.respond(204, "text/plain", "", {{"Access-Control-Allow-Methods", "GET, POST, DELETE"},
                                        {"Access-Control-Allow-Headers", "Content-Type, Authorization"}});
      return;
    }
    bool page = req->method == "GET" && (req->path == "/" || req->path == "/index.html");  // static; API calls still need the token
    if (!page && !opts_.token.empty() && !token_equal(req->header("authorization"), "Bearer " + opts_.token)) {
      c.json(401, R"({"error":"unauthorized"})");
      return;
    }
    Json body = Json::object();
    if (!req->body.empty() && req->path != "/upload") {
      try {
        body = Json::parse(req->body);
      } catch (...) {
        c.json(400, R"({"error":"invalid JSON body"})");
        return;
      }
    }
    try {
      route(c, *req, body);
    } catch (const std::exception& e) {
      c.json(500, Json{{"error", e.what()}}.dump());
    }
  }

  void route(net::Connection& c, const net::Request& req, const Json& body) {
    static const std::regex session_re(R"(^/session/([A-Za-z0-9_]+)(/[a-z]+)?$)");
    static const std::regex permission_re(R"(^/permission/([A-Za-z0-9_]+)$)");
    static const std::regex question_re(R"(^/question/([A-Za-z0-9_]+)$)");
    std::smatch m;
    auto& M = req.method;

    if (M == "GET" && (req.path == "/" || req.path == "/index.html"))
      return void(c.respond(200, "text/html; charset=utf-8", embedded::web_index));
    if (M == "GET" && req.path == "/health") return void(c.json(200, Json{{"version", kVersion}}.dump()));
    if (M == "GET" && req.path == "/config") return void(c.json(200, redacted_config(app_.config.raw).dump()));
    if (M == "GET" && req.path == "/info") {
      auto d = app_.providers->default_model();
      std::string update;
      {
        std::lock_guard lock(mu_);
        update = update_;
      }
      return void(c.json(200, Json{{"version", kVersion}, {"project", app_.root.string()}, {"default_model", d ? d->ref() : ""},
                                   {"update", update}}.dump()));
    }
    if (M == "GET" && req.path == "/models") {
      Json out = Json::array();
      for (auto& p : app_.providers->providers()) {
        if (!app_.providers->usable(p)) continue;
        for (auto& mdl : app_.providers->visible_models(p))
          out.push_back({{"id", p.id + "/" + mdl.id}, {"name", mdl.name}, {"free", mdl.free()}, {"context", mdl.context},
                         {"vision", mdl.vision}});
      }
      return void(c.json(200, out.dump()));
    }
    if (M == "GET" && req.path == "/agents") {
      Json out = Json::array();
      for (auto* a : app_.agents->list())
        out.push_back({{"name", a->name}, {"description", a->description}, {"mode", a->mode == agent::Mode::subagent ? "subagent" : a->mode == agent::Mode::all ? "all" : "primary"}});
      return void(c.json(200, out.dump()));
    }
    if (M == "GET" && req.path == "/commands") {
      Json out = Json::array();
      for (auto& cmd : app_.commands()) out.push_back({{"name", cmd.name}, {"description", cmd.description}});
      return void(c.json(200, out.dump()));
    }
    if (M == "POST" && req.path == "/upload") {  // raw body; ?name=file.png -> {"path"}
      auto name = std::filesystem::path(req.param("name")).filename().string();
      if (name.empty() || name == "." || name == "..") return void(c.json(400, R"({"error":"name is required"})"));
      auto dir = paths::data_dir() / "uploads" / make_id("up");
      std::error_code ec;
      std::filesystem::create_directories(dir, ec);
      std::ofstream(dir / name, std::ios::binary) << req.body;
      return void(c.json(201, Json{{"path", (dir / name).string()}, {"name", name}, {"bytes", req.body.size()}}.dump()));
    }
    if (M == "GET" && req.path == "/event") {
      c.start_sse();
      {
        std::lock_guard lock(bus_.mu);
        bus_.subscribers.push_back(&c);
      }
      while (true) {  // keep-alive until the client goes away
        std::this_thread::sleep_for(15s);
        std::lock_guard lock(bus_.mu);
        if (!c.write(": ping\n\n")) {
          bus_.subscribers.remove(&c);
          return;
        }
      }
    }
    if (req.path == "/session") {
      if (M == "GET") {
        Json out = Json::array();
        for (auto& s : app_.store->list()) out.push_back(session::to_json(s));
        return void(c.json(200, out.dump()));
      }
      if (M == "POST") {
        auto s = app_.store->create(body.value("agent", app_.config.default_agent), body.value("model", ""));
        if (!s) return void(c.json(500, Json{{"error", s.error().message}}.dump()));
        return void(c.json(201, session::to_json(*s).dump()));
      }
    }
    if (std::regex_match(req.path, m, permission_re) && M == "POST") {
      auto r = body.value("reply", "reject");
      std::lock_guard lock(pending_.mu);
      auto it = pending_.replies.find(m[1]);
      if (it == pending_.replies.end()) return void(c.json(404, R"({"error":"no such permission request"})"));
      it->second = r == "always" ? permission::Reply::always : r == "once" ? permission::Reply::once : permission::Reply::reject;
      pending_.cv.notify_all();
      return void(c.json(200, R"({"ok":true})"));
    }
    if (std::regex_match(req.path, m, question_re) && M == "POST") {
      std::lock_guard lock(pending_.mu);
      auto it = pending_.answers.find(m[1]);
      if (it == pending_.answers.end()) return void(c.json(404, R"({"error":"no such question"})"));
      it->second = body.value("answer", "");
      pending_.cv.notify_all();
      return void(c.json(200, R"({"ok":true})"));
    }
    if (std::regex_match(req.path, m, session_re)) {
      std::string id = m[1], action = m[2];
      auto info = app_.store->get(id);
      if (!info) return void(c.json(404, Json{{"error", info.error().message}}.dump()));
      if (action.empty() && M == "GET") {
        auto j = session::to_json(*info);
        j["busy"] = busy(id);  // a client that lost its stream checks this, then resumes on /event or reloads
        return void(c.json(200, j.dump()));
      }
      if (action.empty() && M == "DELETE") {
        {
          std::lock_guard lock(mu_);  // drop its runner too; never delete a session mid-turn
          if (auto it = sessions_.find(id); it != sessions_.end()) {
            std::unique_lock busy(it->second->busy, std::try_to_lock);
            if (!busy) return void(c.json(409, R"({"error":"session is busy"})"));
            busy.unlock();
            sessions_.erase(it);
          }
        }
        std::error_code ec;
        std::filesystem::remove_all(app_.store->dir() / id, ec);
        return void(c.json(200, R"({"ok":true})"));
      }
      if (action == "/message" && M == "GET") {
        Json out = Json::array();
        if (auto ms = app_.store->messages(id))
          for (auto& msg : *ms) out.push_back(llm::to_json(msg));
        return void(c.json(200, out.dump()));
      }
      if (action == "/title" && M == "POST") {
        info->title = body.value("title", info->title);
        app_.store->save(*info);
        return void(c.json(200, session::to_json(*info).dump()));
      }
      if (action == "/share" && M == "GET") {
        auto ms = app_.store->messages(id);
        return void(c.respond(200, "text/html; charset=utf-8", session::export_html(*info, ms ? *ms : std::vector<llm::Message>{}, true),
                              {{"Content-Disposition", "attachment; filename=\"" + id + ".html\""}}));
      }
      if (action == "/turns" && M == "GET") {
        Json out = Json::array();
        for (auto& t : live(id).runner->turns(*info)) out.push_back({{"turn", t.index}, {"text", t.text}});
        return void(c.json(200, out.dump()));
      }
      if ((action == "/revert" || action == "/fork") && M == "POST") {
        auto& l = live(id);
        std::unique_lock busy(l.busy, std::try_to_lock);
        if (!busy) return void(c.json(409, R"({"error":"session is busy"})"));
        size_t n = body.value("turn", SIZE_MAX);
        if (action == "/revert") {
          auto r = l.runner->revert(*info, n);
          return void(c.json(r ? 200 : 400, r ? Json{{"text", *r}}.dump() : Json{{"error", r.error().message}}.dump()));
        }
        auto f = l.runner->fork(*info, n);
        return void(c.json(f ? 201 : 400, f ? session::to_json(*f).dump() : Json{{"error", f.error().message}}.dump()));
      }
      if (action == "/abort" && M == "POST") {
        live(id).cancel = true;
        return void(c.json(200, R"({"ok":true})"));
      }
      if (action == "/message" && M == "POST") return prompt(c, *info, body);
      if ((action == "/undo" || action == "/compact") && M == "POST") {
        auto& l = live(id);
        std::unique_lock busy(l.busy, std::try_to_lock);
        if (!busy) return void(c.json(409, R"({"error":"session is busy"})"));
        if (action == "/undo") {
          auto r = l.runner->undo(*info);
          return void(c.json(r ? 200 : 400, r ? Json{{"changes", *r}}.dump() : Json{{"error", r.error().message}}.dump()));
        }
        session::Events quiet;
        auto r = l.runner->compact(*info, quiet);
        return void(c.json(r ? 200 : 500, r ? R"({"ok":true})" : Json{{"error", r.error().message}}.dump()));
      }
    }
    c.json(404, R"({"error":"not found"})");
  }

  void prompt(net::Connection& c, session::Info info, const Json& body) {
    auto text = body.value("text", "");
    if (auto name = body.value("command", ""); !name.empty()) {  // custom slash command
      auto commands = app_.commands();
      auto* cmd = command::find(commands, name);
      if (!cmd) return void(c.json(404, Json{{"error", "unknown command /" + name}}.dump()));
      text = command::expand(*cmd, body.value("arguments", ""), app_.root);
      if (cmd->agent) info.agent = *cmd->agent;
    }
    if (text.empty()) return void(c.json(400, R"({"error":"text is required"})"));
    auto& l = live(info.id);
    std::unique_lock busy(l.busy, std::try_to_lock);
    if (!busy) return void(c.json(409, R"({"error":"session is busy"})"));
    if (body.contains("agent")) info.agent = body["agent"];
    if (auto m = permission::parse_mode(body.value("mode", ""))) l.runner->set_mode(*m);
    if (body.contains("effort") && body["effort"].is_string()) l.runner->set_effort(body["effort"].get<std::string>());
    if (body.contains("goal")) info.goal = body["goal"];
    session::PromptOptions po;
    if (body.contains("model")) po.model = body["model"].get<std::string>();
    po.attachments = body.value("files", std::vector<std::string>{});
    l.cancel = false;
    c.start_sse();
    StreamEvents ev(c, bus_, info.id);
    std::mutex ping_mu;
    std::condition_variable ping_cv;
    bool finished = false;
    std::thread pinger([&] {
      std::unique_lock lock(ping_mu);
      while (!ping_cv.wait_for(lock, 15s, [&] { return finished; })) ev.ping();
    });
    {
      std::lock_guard lock(streams_mu_);
      streams_[info.id] = &ev;
    }
    auto r = l.runner->prompt(info, text, ev, po);
    {
      std::lock_guard lock(streams_mu_);
      streams_.erase(info.id);
    }
    {
      std::lock_guard lock(ping_mu);
      finished = true;
    }
    ping_cv.notify_one();
    pinger.join();
    if (r) ev.emit("done", {{"text", *r}, {"agent", info.agent}, {"mode", permission::to_string(l.runner->mode())}, {"cost", info.cost}, {"input_tokens", info.usage.input}, {"output_tokens", info.usage.output}});
    else ev.emit("error", {{"message", r.error().message}});
  }

  cli::App& app_;
  Options opts_;
  std::mutex mu_;
  std::map<std::string, std::unique_ptr<Live>> sessions_;
  Pending pending_;
  Bus bus_;
  std::string update_;  // newer release tag, if any (guarded by mu_)
  static constexpr int kMaxConnections = 256;
  std::atomic<int> active_{0};
  std::mutex streams_mu_;  // held while emitting, so a stream can't be removed mid-write
  std::map<std::string, StreamEvents*> streams_;  // session id -> the request streaming its turn
};

}  // namespace

int serve(cli::App& app, const Options& opts) { return Server(app, opts).run(); }

}  // namespace shaman::server
