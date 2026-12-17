// run, run --attach, and the line-based interface.
#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#endif
#include <unistd.h>

#include <format>
#include <iostream>
#include <iterator>

#include "shaman/cli/commands.hpp"
#include "shaman/cli/render.hpp"
#include "shaman/command/command.hpp"
#include "shaman/core/strings.hpp"
#include "shaman/extras/notify.hpp"
#include "shaman/http/http.hpp"
#include "shaman/http/sse.hpp"
#include "shaman/version.hpp"

namespace shaman::cli {

Result<session::Info> open_session(App& app, const Options& o) {
  if (o.session) return app.store->get(*o.session);
  if (o.cont)
    if (auto latest = app.store->latest()) return *latest;
  auto agent = o.agent.value_or(app.config.default_agent);
  auto* a = app.agents->find(agent);
  if (!a || a->mode == agent::Mode::subagent) return fail("unknown primary agent: " + agent);
  return app.store->create(agent, o.model.value_or(""));
}

// Piped input joins the prompt (`git diff | shaman run "review this"`). With no prompt
// argument stdin is the prompt, so wait for it. With one, read stdin only if input is
// ready soon: agents and CI often leave stdin an open pipe nobody writes to, and a
// blocking read there hangs the run forever.
static bool stdin_ready(int timeout_ms) {
#ifdef _WIN32
  HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
  if (GetFileType(h) != FILE_TYPE_PIPE) return true;  // a redirected file: read it
  for (int waited = 0;; waited += 10) {
    DWORD avail = 0;
    if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) return true;  // closed: the read ends at once
    if (avail > 0) return true;
    if (waited >= timeout_ms) return false;
    Sleep(10);
  }
#else
  pollfd p{STDIN_FILENO, POLLIN, 0};
  return poll(&p, 1, timeout_ms) > 0 && (p.revents & (POLLIN | POLLHUP));
#endif
}

static std::string read_stdin_if_piped(std::string message) {
  if (!stdin_is_tty() && (message.empty() || stdin_ready(200))) {
    std::string piped(std::istreambuf_iterator<char>(std::cin), {});
    if (!piped.empty()) message = message.empty() ? piped : message + "\n\n" + piped;
  }
  return message;
}

int cmd_run(App& app, const Options& o, std::string message) {
  message = read_stdin_if_piped(std::move(message));
  auto s = open_session(app, o);
  if (!s) return std::cerr << "error: " << s.error().message << "\n", 1;
  if (o.agent) s->agent = *o.agent;
  if (o.goal) s->goal = *o.goal;
  session::PromptOptions po;
  po.model = o.model;
  po.attachments = o.files;
  std::optional<std::string> command_subagent;
  if (o.command) {
    auto commands = app.commands();
    auto* c = command::find(commands, *o.command);
    if (!c) return std::cerr << "unknown command: " << *o.command << "\n", 2;
    message = command::expand(*c, message, app.root);
    if (c->subagent) command_subagent = *c->subagent;
    if (c->agent) s->agent = *c->agent;
    if (c->model && !po.model) po.model = c->model;
  }
  if (str::trim(message).empty()) return std::cerr << "shaman run: no message\n", 2;

  auto services = app.services(ask_terminal, &g_cancel, o.yolo, question_terminal);
  if (!can_ask()) services.question = nullptr;  // nobody to answer: do not offer the question tool
  session::Runner runner(std::move(services));
  if (o.accept_edits) runner.set_mode(permission::Mode::accept_edits);
  if (o.effort) runner.set_effort(*o.effort);
  TerminalEvents term(o.reasoning);
  JsonEvents json;
  session::Events& ev = o.json ? static_cast<session::Events&>(json) : term;
  if (command_subagent) {
    auto* sub = app.agents->find(*command_subagent);
    if (!sub) return std::cerr << "unknown subagent: " << *command_subagent << "\n", 2;
    auto r = runner.run_subagent(*s, *command_subagent, message, ev);
    std::cout << (r ? *r : r.error().message) << "\n";
    return r ? 0 : 1;
  }

  g_busy = true;
  auto r = runner.prompt(*s, message, ev, po);
  g_busy = false;
  term.finish();
  if (!r) {
    // Don't leave an empty session behind when the very first turn failed early (bad model, no key).
    auto ms = app.store->messages(s->id);
    if (!o.session && !o.cont && ms && ms->empty()) {
      std::error_code ec;
      std::filesystem::remove_all(app.store->dir() / s->id, ec);
    }
    return std::cerr << "error: " << r.error().message << "\n", 1;
  }
  return 0;
}

int cmd_attach(const Options& o, std::string message) {
  message = read_stdin_if_piped(std::move(message));
  auto base = *o.attach;
  while (base.ends_with("/")) base.pop_back();
  const char* token = std::getenv("SHAMAN_SERVER_TOKEN");
  auto headers = [&] {
    std::vector<std::pair<std::string, std::string>> h{{"Content-Type", "application/json"}};
    if (token && *token) h.emplace_back("Authorization", std::string("Bearer ") + token);
    return h;
  };
  std::string sid = o.session.value_or("");
  if (sid.empty()) {
    http::Request req{"POST", base + "/session", headers(), Json{{"agent", o.agent.value_or("build")}}.dump()};
    auto res = http::send(req);
    if (!res || res->status >= 300) return std::cerr << "cannot create session on " << base << "\n", 1;
    sid = Json::parse(res->body).value("id", "");
  }
  Json body = {{"text", message}};
  if (o.model) body["model"] = *o.model;
  if (!o.files.empty()) body["files"] = o.files;
  http::Request req{"POST", base + "/session/" + sid + "/message", headers(), body.dump()};
  http::SseParser sse;
  TerminalEvents term(o.reasoning);
  int code = 0;
  auto res = http::stream(req, [&](std::string_view chunk) {
    sse.feed(chunk, [&](const http::SseEvent& e) {
      auto d = Json::parse(e.data);
      if (o.json) return void(std::cout << Json{{"type", e.event}, {"data", d}}.dump() << "\n" << std::flush);
      if (e.event == "text") term.text(d.value("text", ""));
      else if (e.event == "reasoning") term.reasoning(d.value("text", ""));
      else if (e.event == "tool_end") term.tool_end({d.value("id", ""), d.value("name", ""), Json::object()},
                                                    {d.value("output", ""), d.value("is_error", false), d.value("title", "")});
      else if (e.event == "notice") term.notice(d.value("text", ""));
      else if (e.event == "error") std::cerr << "error: " << d.value("message", "") << "\n", code = 1;
      else if (e.event == "question") {
        std::vector<std::string> opts = d.value("options", std::vector<std::string>{});
        auto a = question_terminal({d.value("question", ""), opts, d.value("multiple", false)});
        http::send({"POST", base + "/question/" + d.value("id", ""), headers(), Json{{"answer", a ? *a : ""}}.dump()});
      } else if (e.event == "permission") {
        auto reply = ask_terminal({d.value("permission", ""), d.value("subject", ""), d.value("title", "")});
        std::string r = reply == permission::Reply::always ? "always" : reply == permission::Reply::once ? "once" : "reject";
        http::send({"POST", base + "/permission/" + d.value("id", ""), headers(), Json{{"reply", r}}.dump()});
      }
    });
    return true;
  });
  term.finish();
  if (!res) return std::cerr << "error: " << res.error().message << "\n", 1;
  if (res->status >= 300) return std::cerr << "error: HTTP " << res->status << " " << res->body << "\n", 1;
  return code;
}

int cmd_repl(App& app, Options o) {
  auto s = open_session(app, o);
  if (!s) return std::cerr << "error: " << s.error().message << "\n", 1;
  session::Runner runner(app.services(ask_terminal, &g_cancel, o.yolo, question_terminal));
  if (o.accept_edits) runner.set_mode(permission::Mode::accept_edits);
  if (o.effort) runner.set_effort(*o.effort);
  auto commands = app.commands();
  bool color = stdout_is_tty();
  auto model = app.providers->resolve(o.model.value_or(s->model));
  if (!model) model = app.providers->default_model();
  std::cout << std::format("shaman {} | agent {} | model {} | session {}\n/help for commands, esc to stop · ^C stops a turn, ^D quits\n",
                           kVersion, s->agent, model ? model->ref() : "?", s->id);
  std::string line;
  while (true) {
    std::cout << (color ? "\x1b[1m> \x1b[0m" : "> ") << std::flush;
    if (!std::getline(std::cin, line)) break;
    line = str::trim(line);
    if (line.empty()) continue;
    session::PromptOptions po;
    po.model = o.model;
    if (line.starts_with("/")) {
      auto sp = line.find(' ');
      auto cmd = line.substr(1, sp == std::string::npos ? std::string::npos : sp - 1);
      auto arg = sp == std::string::npos ? "" : str::trim(line.substr(sp + 1));
      if (cmd == "exit" || cmd == "quit") break;
      if (cmd == "goal" && !arg.empty()) {
        s->goal = arg;
        app.store->save(*s);
        std::cout << "goal set: " << arg << "\n";
        line = "Work towards the goal: " + arg;
        goto run_turn;
      }
      if (cmd == "help") {
        std::cout << "/new /sessions /agent <name> /mode <m> /effort <e> /model <ref> /models /goal <text> /undo /redo /turns /revert <n> /fork [n] /compact /todos /cost /exit /quit";
        for (auto& c : commands) std::cout << " /" << c.name;
        std::cout << "\n";
        continue;
      }
      if (cmd == "new") {
        if (auto n = app.store->create(s->agent, s->model)) s = n, std::cout << "new session " << s->id << "\n";
        continue;
      }
      if (cmd == "goal") {
        s->goal = arg;
        app.store->save(*s);
        std::cout << (arg.empty() ? "goal cleared" : "goal set: " + arg) << "\n";
        if (arg.empty()) continue;
        line = "Work towards the goal: " + arg;
      }
      if (cmd == "sessions") {
        for (auto& i : app.store->list()) std::cout << "  " << i.id << "  " << i.title << "\n";
        continue;
      }
      if (cmd == "agent") {
        auto* a = app.agents->find(arg);
        if (a && a->mode != agent::Mode::subagent) s->agent = arg, std::cout << "agent: " << arg << "\n";
        else std::cout << "unknown primary agent\n";
        continue;
      }
      if (cmd == "effort") {
        runner.set_effort(arg == "default" ? "" : arg);
        std::cout << "reasoning effort: " << (arg.empty() ? "default" : arg) << "\n";
        continue;
      }
      if (cmd == "mode") {
        if (arg == "plan") s->agent = "plan", std::cout << "mode: plan\n";
        else if (auto m = permission::parse_mode(arg)) {
          if (s->agent == "plan") s->agent = "build";
          runner.set_mode(*m);
          std::cout << "mode: " << permission::to_string(*m) << "\n";
        } else std::cout << "modes: default, acceptEdits, plan, yolo\n";
        continue;
      }
      if (cmd == "model") {
        auto m = app.providers->resolve(arg);
        if (m) o.model = m->ref(), std::cout << "model: " << m->ref() << "\n";
        else std::cout << m.error().message << "\n";
        continue;
      }
      if (cmd == "models") {
        print_models(app, false);
        continue;
      }
      if (cmd == "undo") {
        auto r = runner.undo(*s);
        std::cout << (r ? *r : r.error().message) << "\n";
        continue;
      }
      if (cmd == "redo") {
        auto r = runner.redo(*s);
        std::cout << (r ? *r : r.error().message) << "\n";
        continue;
      }
      if (cmd == "turns") {
        for (auto& t : runner.turns(*s)) std::cout << "  #" << t.index + 1 << "  " << str::replace_all(t.text.substr(0, 70), "\n", " ") << "\n";
        continue;
      }
      if (cmd == "revert" || cmd == "fork") {
        size_t n = arg.empty() ? (cmd == "fork" ? SIZE_MAX : runner.turns(*s).size()) : 0;
        if (!arg.empty()) {
          auto parsed = str::parse_uint(arg);
          if (!parsed || *parsed == 0) { std::cout << "usage: /" << cmd << " <turn number> (see /turns)\n"; continue; }
          n = size_t(*parsed);
        }
        if (cmd == "revert") {
          if (n == 0) { std::cout << "usage: /revert <turn number> (see /turns)\n"; continue; }
          auto r = runner.revert(*s, n - 1);
          std::cout << (r ? "reverted; the message was: " + *r : r.error().message) << "\n";
        } else {
          auto r = runner.fork(*s, n == SIZE_MAX ? n : n - 1);
          if (r) s = r, std::cout << "forked into " << s->id << "\n";
          else std::cout << r.error().message << "\n";
        }
        continue;
      }
      if (cmd == "compact") {
        TerminalEvents ev;
        if (auto r = runner.compact(*s, ev); !r) std::cout << r.error().message << "\n";
        continue;
      }
      if (cmd == "todos") {
        for (auto& t : runner.todos()) std::cout << "  [" << t.status << "] " << t.content << "\n";
        continue;
      }
      if (cmd == "cost") {
        std::cout << std::format("tokens in {} out {} (cached {}), ${:.4f}\n", s->usage.input, s->usage.output, s->usage.cache_read, s->cost);
        continue;
      }
      auto* c = command::find(commands, cmd);
      if (!c) {
        std::cout << "unknown command; /help\n";
        continue;
      }
      line = command::expand(*c, arg, app.root);
      if (c->model) po.model = c->model;
    }
  run_turn:
    TerminalEvents ev(o.reasoning);
    g_cancel = false;
    g_busy = true;
    auto t0 = std::chrono::steady_clock::now();
    auto r = runner.prompt(*s, line, ev, po);
    g_busy = false;
    auto ns = extras::notify_settings(app.config);
    if (std::chrono::steady_clock::now() - t0 >= std::chrono::seconds(ns.min_seconds) && !g_cancel)
      extras::notify(ns, "shaman", r ? "Done: " + s->title : "Error: " + r.error().message);
    ev.finish();
    if (g_cancel) std::cout << "(stopped)\n";
    else if (!r) std::cerr << "error: " << r.error().message << "\n";
  }
  return 0;
}

}  // namespace shaman::cli
