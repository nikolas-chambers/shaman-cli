// models, auth, agents, sessions, export, import, share, stats, mcp, plugins, pr
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>

#include "shaman/cli/commands.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif
#include "shaman/cli/render.hpp"
#include "shaman/core/paths.hpp"
#include "shaman/core/process.hpp"
#include "shaman/core/strings.hpp"
#include "shaman/http/http.hpp"
#include "shaman/mcp/mcp.hpp"
#include "shaman/mcp/oauth.hpp"
#include "shaman/provider/catalog.hpp"
#include "shaman/session/archive.hpp"
#include "shaman/tui/app.hpp"

namespace shaman::cli {
namespace fs = std::filesystem;

void print_models(App& app, bool all) {
  for (auto& p : app.providers->providers()) {
    bool usable = app.providers->usable(p);
    if (!usable && !all) continue;
    auto key = app.providers->key(p);
    auto models = app.providers->visible_models(p);
    std::cout << std::format("{} {}\n", p.name,
                             usable ? "(" + key.source + ")" : "(needs " + (p.env.empty() ? "a key" : p.env.front()) + ")");
    for (auto& m : models)
      std::cout << std::format("  {:<44} {}{}\n", p.id + "/" + m.id, m.name,
                               m.free() ? "  free" : m.cost_input > 0 ? std::format("  ${}/${} per 1M", m.cost_input, m.cost_output) : "");
    if (size_t hidden = p.models.size() - models.size(); hidden > 0)
      std::cout << std::format("  ({} more, not tuned for shaman: `tunedOnly: false` lists them; any works by name)\n", hidden);
    else if (models.empty()) std::cout << "  (any model id; `shaman models --refresh` lists them)\n";
  }
}

int cmd_models(App& app, const Args& args) {
  if (args.has("refresh")) {
    for (auto& p : app.providers->providers()) {
      if (!app.providers->usable(p)) continue;
      auto r = provider::refresh(p, app.providers->key(p).key);
      std::cerr << (r ? std::format("{}: {} models\n", p.id, r->size()) : p.id + ": " + r.error().message + "\n");
    }
    std::error_code ec;
    auto fresh = App::create(std::filesystem::current_path(ec), false, true);
    if (fresh) print_models(**fresh, args.has("all"));
    return 0;
  }
  print_models(app, args.has("all"));
  return 0;
}

// Read a line without echoing it (keys typed at `shaman auth login`).
static std::string read_secret() {
  std::string line;
#ifdef _WIN32
  HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  DWORD mode = 0;
  bool console = GetConsoleMode(in, &mode);
  if (console) SetConsoleMode(in, mode & ~ENABLE_ECHO_INPUT);
  std::getline(std::cin, line);
  if (console) SetConsoleMode(in, mode);
#else
  termios old{};
  bool tty = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &old) == 0;
  if (tty) {
    termios quiet = old;
    quiet.c_lflag &= ~tcflag_t(ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
  }
  std::getline(std::cin, line);
  if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &old);
#endif
  return line;
}

int cmd_auth(App& app, const Args& args) {
  auto& pos = args.positional;
  auto sub = pos.size() > 1 ? pos[1] : "list";
  if (sub == "list" || sub == "ls" || sub == "status") {
    for (auto& p : app.providers->providers()) {
      auto k = app.providers->key(p);
      std::cout << std::format("  {:<12} {}\n", p.id, k.source.empty() ? "-" : k.source);
    }
    return 0;
  }
  if (sub == "login") {
    std::string id = pos.size() > 2 ? pos[2] : "";
    if (id.empty()) {
      std::cout << "Provider (";
      for (auto& p : app.providers->providers())
        if (!p.keyless) std::cout << p.id << " ";
      std::cout << "): ";
      std::getline(std::cin, id);
      id = str::trim(id);
    }
    auto* p = app.providers->find(id);
    if (!p) return std::cerr << "unknown provider: " << id << "\n", 1;
    if (!p->key_url.empty()) std::cout << "Get a key at " << p->key_url << "\n";
    std::cout << "API key for " << p->name << " (input hidden): " << std::flush;
    std::string key = str::trim(read_secret());
    std::cout << "\n";
    if (key.empty()) return std::cerr << "no key entered\n", 1;
    if (auto r = app.auth->set(id, key); !r) return std::cerr << r.error().message << "\n", 1;
    std::cout << "Saved to " << (app.auth->in_keychain(id) ? app.auth->location() : "auth.json") << ". `shaman models` now lists "
              << p->name << " models.\n";
    return 0;
  }
  if (sub == "secure") {
    auto r = app.auth->secure();
    if (!r) return std::cerr << r.error().message << "\n", 1;
    std::cout << "Moved " << *r << " key(s) into the " << app.auth->location() << ".\n";
    return 0;
  }
  if (sub == "logout") {
    if (pos.size() < 3) return std::cerr << "usage: shaman auth logout <provider>\n", 2;
    auto r = app.auth->remove(pos[2]);
    return r ? 0 : (std::cerr << r.error().message << "\n", 1);
  }
  return std::cerr << "usage: shaman auth login|list|logout [provider] | secure\n", 2;
}

int cmd_agents(App& app, const Args& args) {
  auto& pos = args.positional;
  if (pos.size() > 2 && pos[1] == "create") {
    auto path = app.root / ".shaman" / "agents" / (pos[2] + ".md");
    std::error_code ec;
    if (fs::exists(path, ec)) return std::cerr << path.string() << " exists\n", 1;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream(path) << "---\ndescription: What this agent is for\nmode: primary\n# model: opencode/big-pickle\n"
                           "# tools: read, grep, glob, list, bash\n---\nYou are ... Describe how the agent should work.\n";
    std::cout << "Created " << path.lexically_relative(app.root).string() << "\n";
    return 0;
  }
  for (auto* a : app.agents->list())
    std::cout << std::format("  {:<10} {:<9} {}\n", a->name, a->mode == agent::Mode::subagent ? "subagent" : a->mode == agent::Mode::all ? "all" : "primary", a->description);
  return 0;
}

static void print_session(const session::Info& s) {
  std::cout << std::format("  {}  {:<8} {:>8} tok  {}\n", s.id, s.agent, s.usage.total(), s.title);
}

int cmd_sessions(App& app, const Args&) {
  for (auto& s : app.store->list()) print_session(s);
  return 0;
}

int cmd_session(App& app, const Args& args) {
  auto& pos = args.positional;
  std::string sub = pos.size() > 1 ? pos[1] : "";
  if (sub == "archive") {
    if (pos.size() < 3) return std::cerr << "usage: shaman session archive <id>\n", 2;
    if (auto r = app.store->archive(pos[2]); !r) return std::cerr << r.error().message << "\n", 1;
    std::cout << "archived " << pos[2] << "\n";
    return 0;
  }
  if (sub == "unarchive") {
    if (pos.size() < 3) return std::cerr << "usage: shaman session unarchive <id>\n", 2;
    if (auto r = app.store->unarchive(pos[2]); !r) return std::cerr << r.error().message << "\n", 1;
    std::cout << "unarchived " << pos[2] << "\n";
    return 0;
  }
  if (sub == "list" || sub.empty()) {
    bool archived = args.has("archived");
    for (auto& s : archived ? app.store->list_archived() : app.store->list()) print_session(s);
    return 0;
  }
  std::cerr << "usage: shaman session archive|unarchive|list [--archived]\n";
  return 2;
}

static Result<session::Info> pick(App& app, const Args& args) {
  if (args.positional.size() > 1) return app.store->get(args.positional[1]);
  if (auto l = app.store->latest()) return *l;
  return fail("no sessions");
}

int cmd_export(App& app, const Args& args) {
  auto s = pick(app, args);
  if (!s) return std::cerr << s.error().message << "\n", 1;
  auto ms = app.store->messages(s->id);
  if (!ms) return std::cerr << ms.error().message << "\n", 1;
  auto fmt = args.get("format").value_or("md");
  bool sanitize = args.has("sanitize") || args.has("redact");
  std::string out = fmt == "json" ? session::export_json(*s, *ms, sanitize).dump(2)
                  : fmt == "html" ? session::export_html(*s, *ms, sanitize)
                                  : session::export_markdown(*s, *ms, sanitize);
  if (auto path = args.get("output")) {
    std::ofstream(*path) << out;
    std::cerr << "wrote " << *path << "\n";
  } else {
    std::cout << out;
  }
  return 0;
}

int cmd_fork(App& app, const Args& args) {
  auto s = pick(app, args);
  if (!s) return std::cerr << s.error().message << "\n", 1;
  session::Runner runner(app.services(nullptr, nullptr, false));
  size_t n = SIZE_MAX;
  if (auto turn = args.get("turn")) {
    auto parsed = str::parse_uint(*turn);
    if (!parsed || *parsed == 0) return std::cerr << "usage: shaman fork [id] [--turn N]\n", 2;
    n = size_t(*parsed) - 1;
  }
  auto f = runner.fork(*s, n);
  if (!f) return std::cerr << f.error().message << "\n", 1;
  std::cout << "forked " << s->id << " -> " << f->id << " (continue with: shaman -s " << f->id << ")\n";
  return 0;
}

int cmd_import(App& app, const Args& args) {
  if (args.positional.size() < 2) return std::cerr << "usage: shaman import <file.json>\n", 2;
  std::ifstream in(args.positional[1]);
  if (!in) return std::cerr << "cannot read " << args.positional[1] << "\n", 1;
  try {
    auto r = session::import_json(*app.store, Json::parse(in));
    if (!r) return std::cerr << r.error().message << "\n", 1;
    std::cout << "imported as " << r->id << " (continue with: shaman -s " << r->id << ")\n";
    return 0;
  } catch (const std::exception& e) {
    return std::cerr << "invalid file: " << e.what() << "\n", 1;
  }
}

// Writes a self-contained HTML page. With config "share": {"url": ..., "token": ...}
// the page is also POSTed there and the returned {"url"} printed.
int cmd_share(App& app, const Args& args) {
  auto s = pick(app, args);
  if (!s) return std::cerr << s.error().message << "\n", 1;
  auto ms = app.store->messages(s->id);
  if (!ms) return std::cerr << ms.error().message << "\n", 1;
  auto html = session::export_html(*s, *ms);
  auto dir = paths::data_dir() / "shares";
  std::error_code ec;
  fs::create_directories(dir, ec);
  auto path = dir / (s->id + ".html");
  std::ofstream(path) << html;
  std::cout << "page: " << path.string() << "\n";
  auto share = app.config.raw.value("share", Json::object());
  if (share.is_object() && share.contains("url")) {
    http::Request req{"POST", share["url"], {{"Content-Type", "text/html"}}, html};
    if (share.contains("token")) req.headers.emplace_back("Authorization", "Bearer " + share["token"].get<std::string>());
    auto res = http::send(req);
    if (!res || res->status >= 300) return std::cerr << "upload failed\n", 1;
    try {
      std::cout << "url:  " << Json::parse(res->body).value("url", res->body) << "\n";
    } catch (...) {
      std::cout << "url:  " << res->body << "\n";
    }
  }
  return 0;
}

int cmd_stats(App& app, const Args& args) {
  auto days_parsed = str::parse_int(args.get("days").value_or("0"));
  if (!days_parsed || *days_parsed < 0 || *days_parsed > 36500) return std::cerr << "usage: shaman stats [--days N]\n", 2;
  int days = int(*days_parsed);
  auto st = session::compute_stats(*app.store, days);
  std::cout << std::format("{}\n  sessions {}   turns {}   messages {}\n  tokens {} in / {} out ({} cached)   cost ${:.4f}\n"
                           "  tool calls {} ({} errors)\n",
                           days ? std::format("Last {} days", days) : "All time", st.sessions, st.turns, st.messages,
                           st.input_tokens, st.output_tokens, st.cache_read, st.cost, st.tool_calls, st.tool_errors);
  auto top = [](const char* title, const std::map<std::string, int>& m) {
    std::vector<std::pair<int, std::string>> v;
    for (auto& [k, n] : m) v.emplace_back(n, k);
    std::ranges::sort(v, std::greater{});
    if (v.empty()) return;
    std::cout << "  " << title << ":";
    for (size_t i = 0; i < v.size() && i < 8; ++i) std::cout << " " << v[i].second << " (" << v[i].first << ")";
    std::cout << "\n";
  };
  top("tools", st.tools);
  top("models", st.models);
  top("agents", st.agents);
  return 0;
}

int cmd_usage(App& app, const Args& args) {
  auto model = args.positional.size() > 1 ? app.providers->resolve(args.positional[1]) : app.providers->default_model();
  if (!model) {
    std::cerr << model.error().message << "\n";
    return 1;
  }
  auto r = app.usage->report(model->ref());
  auto& l = model->model.limits;
  auto show = [](const char* name, int64_t used, int limit) {
    std::cout << std::format("  {:<3} {} / {}\n", name, used, limit > 0 ? std::to_string(limit) : "unlimited");
  };
  std::cout << model->ref() << " (shared across shaman processes)\n";
  show("rpm", r.minute_requests, l.rpm);
  show("rpd", r.day_requests, l.rpd);
  show("tpm", r.minute_tokens, l.tpm);
  show("tpd", r.day_tokens, l.tpd);
  return 0;
}

int cmd_search(App& app, const Args& args) {
  if (args.positional.size() < 2) return std::cerr << "usage: shaman search <text>\n", 2;
  auto needle = str::lower(args.positional[1]);
  int hits = 0;
  for (auto& info : app.store->list()) {
    auto msgs = app.store->messages(info.id);
    if (!msgs) continue;
    for (auto& m : *msgs) {
      auto text = m.text();
      auto at = str::lower(text).find(needle);
      if (at == std::string::npos) continue;
      size_t from = at > 40 ? at - 40 : 0;
      auto snippet = str::lines(text.substr(from, 160));
      std::cout << std::format("{}  {}\n    {}\n", info.id, info.title.empty() ? "(no title)" : info.title,
                               snippet.empty() ? "" : snippet.front());
      ++hits;
      break;
    }
  }
  if (!hits) std::cout << "no sessions match\n";
  return 0;
}

int cmd_mcp(App& app, const Args& args) {
  auto& pos = args.positional;
  auto sub = pos.size() > 1 ? pos[1] : "list";
  if (sub == "add" || sub == "setup") {
    if (pos.size() < 3) return std::cerr << "usage: shaman mcp add <name> [url] [--write] [--datapack ID]\n", 2;
    std::string name = pos[2];
    if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
      return std::cerr << "invalid MCP server name: " << name << "\n", 2;
    std::string url = args.get("url").value_or(pos.size() > 3 ? pos[3] : "");
    bool meko = name == "meko";
    Json server;
    if (!url.empty()) {
      server = {{"url", url}};
    } else if (meko) {
      url = "https://mcp.mekodata.ai/mcp";
      server = {{"url", url}};
    } else if (name == "context7") {
      server = {{"url", "https://mcp.context7.com/mcp"}};
      if (args.get("api-key-env")) server["headers"] = {{"Authorization", "Bearer {env:" + *args.get("api-key-env") + "}"}};
    } else if (name == "github") {
      server = {{"url", args.has("read-only") ? "https://api.githubcopilot.com/mcp/readonly" : "https://api.githubcopilot.com/mcp/"}};
    } else if (name == "sentry") {
      auto env_name = args.get("api-key-env").value_or("SENTRY_AUTH_TOKEN");
      server = {{"url", "https://mcp.sentry.dev/mcp"},
                {"headers", {{"Authorization", "Bearer {env:" + env_name + "}"}}}};
    } else if (name == "playwright") {
      server = {{"command", Json::array({"npx", "-y", "@playwright/mcp@latest"})}, {"environment", Json::object()}};
    } else if (name == "chrome-devtools") {
      server = {{"command", Json::array({"npx", "-y", "chrome-devtools-mcp@latest"})}, {"environment", Json::object()}};
    } else if (name == "dbhub") {
      server = {{"command", Json::array({"npx", "-y", "@bytebase/dbhub@latest", "--transport", "http", "--port", "8080", "--dsn", "{env:DBHUB_DSN}"})},
                {"environment", Json::object()}};
    } else {
      return std::cerr << "usage: shaman mcp add <preset>|<name> <url> [--write]\n"
                          "presets: meko, context7, github [--read-only], sentry, playwright, chrome-devtools, dbhub\n", 2;
    }
    Json snippet = {{"mcp", Json{{name, server}}}};
    Json provider;
    if (meko) {
      auto env_name = args.get("api-key-env").value_or("MEKO_API_KEY");
      snippet["mcp"][name]["headers"] = {{"Authorization", "Bearer {env:" + env_name + "}"},
                                         {"User-Agent", "meko-mcp-installer/1.0"}};
      provider = {{"server", name},
                  {"datapackId", args.get("datapack").value_or("")},
                  {"agentId", "shaman"},
                  {"retrieve", !args.has("no-retrieve")},
                  {"capture", !args.has("no-capture")},
                  {"tokenBudget", 4000}};
      snippet["memoryProviders"] = Json::array({provider});
    }
    if (meko && args.has("write")) {
      Json expanded_pre = snippet;
      substitute(expanded_pre, paths::config_dir());
      McpServerConfig pre;
      pre.type = "remote";
      pre.url = url;
      if (expanded_pre["mcp"][name].contains("headers"))
        for (auto& [k, v] : expanded_pre["mcp"][name]["headers"].items())
          if (v.is_string()) pre.headers[k] = v.get<std::string>();
      auto client = mcp::Client::connect(name, pre);
      if (!client) return std::cerr << "Meko verification failed; config not written: " << client.error().message << "\n", 1;
      if (auto tools = (*client)->list_tools(); !tools)
        return std::cerr << "Meko verification failed; config not written: " << tools.error().message << "\n", 1;
      // Meko ties every call to a conversation (local Meko rejects datapack_list without one),
      // so open a setup conversation first. Its id is passed along; a server that doesn't need it ignores it.
      Json list_args = Json::object();
      if (auto conv = (*client)->call_tool("conversation_create",
                                           {{"agent_id", "shaman"}, {"session_id", "shaman-mcp-setup"}, {"title", "shaman mcp add"}});
          conv && conv->is_object() && conv->contains("id") && (*conv)["id"].is_string())
        list_args["conversation_id"] = (*conv)["id"];
      std::vector<std::pair<std::string, std::string>> packs;
      std::string list_error;
      if (auto listed = (*client)->call_tool("datapack_list", list_args); listed) {
        // Meko reports some errors as a normal result: {"error": "...", "detail": "..."}.
        if (listed->is_object() && listed->contains("error"))
          list_error = listed->value("detail", listed->value("error", std::string()));
        Json arr = listed->is_array() ? *listed
                   : listed->contains("datapacks") && (*listed)["datapacks"].is_array() ? (*listed)["datapacks"] : Json::array();
        for (auto& item : arr) {
          if (!item.is_object()) continue;
          auto id = item.value("datapack_id", item.value("id", std::string()));
          auto nm = item.value("datapack_name", item.value("name", id));
          if (!id.empty()) packs.emplace_back(id, nm);
        }
      }
      std::string wanted = args.get("datapack").value_or("");
      std::string selected;
      if (!wanted.empty()) {
        selected = wanted;
        if (!packs.empty()) {
          bool found = false;
          for (auto& [id, nm] : packs)
            if (id == wanted || nm == wanted) { selected = id; found = true; break; }
          if (!found) return std::cerr << "datapack not found: " << wanted << "\n", 1;
        }
      } else if (packs.size() == 1) {
        selected = packs[0].first;
      } else if (packs.empty()) {
        if (!list_error.empty()) return std::cerr << "Meko datapack_list failed: " << list_error << "\n", 1;
        return std::cerr << "no datapacks visible; create one in Meko, then re-run\n", 1;
      } else {
#ifdef _WIN32
        bool tty = false;
#else
        bool tty = isatty(0);
#endif
        std::cout << "Multiple Meko datapacks visible:\n";
        for (size_t i = 0; i < packs.size(); ++i)
          std::cout << "  " << i + 1 << ". " << packs[i].first << "  " << packs[i].second << "\n";
        if (!tty) return std::cerr << "re-run with --datapack <id-or-name>\n", 2;
        std::cout << "Select a datapack (number, id, or name): " << std::flush;
        std::string choice;
        if (!std::getline(std::cin, choice)) return 2;
        choice = str::trim(choice);
        bool numeric = !choice.empty() && std::ranges::all_of(choice, [](unsigned char c) { return std::isdigit(c); });
        if (numeric && choice.size() <= 9) {
          size_t n = std::stoul(choice);
          if (n >= 1 && n <= packs.size()) selected = packs[n - 1].first;
        }
        if (selected.empty())
          for (auto& [id, nm] : packs)
            if (id == choice || nm == choice) { selected = id; break; }
        if (selected.empty()) return std::cerr << "invalid datapack selection\n", 2;
      }
      provider["datapackId"] = selected;
      snippet["memoryProviders"][0] = provider;
      std::cout << "selected datapack: " << selected << "\n";
    }
    if (!args.has("write")) {
      std::cout << snippet.dump(2) << "\n";
      std::cout << "Re-run with --write to install this into " << (paths::config_dir() / "shaman.json").string() << "\n";
      return 0;
    }
    auto target = paths::config_dir() / "shaman.json";
    Json root = Json::object();
    std::error_code ec;
    if (fs::is_regular_file(target, ec)) {
      std::ifstream in(target);
      std::stringstream ss;
      ss << in.rdbuf();
      auto parsed = parse_jsonc(ss.str());
      if (!parsed) return std::cerr << "cannot update " << target.string() << ": " << parsed.error().message << "\n", 1;
      if (!parsed->is_object()) return std::cerr << target.string() << " is not a JSON object; refusing to overwrite\n", 1;
      root = std::move(*parsed);
      auto backup = target;
      backup += ".bak";
      fs::copy_file(target, backup, fs::copy_options::overwrite_existing, ec);
    }
    if (!root.contains("mcp") || !root["mcp"].is_object()) root["mcp"] = Json::object();
    root["mcp"][name] = snippet["mcp"][name];
    if (meko) {
      if (!root.contains("memoryProviders") || !root["memoryProviders"].is_array()) root["memoryProviders"] = Json::array();
      auto& arr = root["memoryProviders"];
      arr.erase(std::remove_if(arr.begin(), arr.end(),
                                 [&](const Json& p) { return p.is_object() && p.value("server", "") == name; }),
                arr.end());
      arr.push_back(provider);
    }
    fs::create_directories(target.parent_path(), ec);
    std::ofstream out(target, std::ios::trunc);
    if (!out) return std::cerr << "cannot write " << target.string() << "\n", 1;
    out << root.dump(2) << "\n";
    if (!out) return std::cerr << "cannot write " << target.string() << "\n", 1;
    std::cout << "wrote " << target.string() << "\n";
    Json expanded = snippet;
    substitute(expanded, paths::config_dir());
    McpServerConfig cfg;
    auto& served = expanded["mcp"][name];
    if (served.contains("command") && served["command"].is_array()) {
      cfg.type = "local";
      for (auto& part : served["command"])
        if (part.is_string()) cfg.command.push_back(part.get<std::string>());
    } else {
      cfg.type = "remote";
      cfg.url = served.value("url", url);
    }
    if (served.contains("environment") && served["environment"].is_object())
      for (auto& [k, v] : served["environment"].items())
        if (v.is_string()) cfg.environment[k] = v.get<std::string>();
    if (served.contains("headers"))
      for (auto& [k, v] : served["headers"].items())
        if (v.is_string()) cfg.headers[k] = v.get<std::string>();
    auto client = mcp::Client::connect(name, cfg);
    if (!client) {
      std::cerr << "config written, but verification failed: " << client.error().message << "\n";
      return 1;
    }
    auto tools = (*client)->list_tools();
    std::cout << "connected: " << (tools ? std::to_string(tools->size()) : std::string("?")) << " tools\n";
    if (meko) {
      if (auto packs = (*client)->call_tool("datapack_list", Json::object()); packs && packs->is_array())
        std::cout << "datapacks: " << packs->size() << "\n";
    }
    return 0;
  }
  if (sub == "remove") {
    if (pos.size() < 3) return std::cerr << "usage: shaman mcp remove <name> [--write]\n", 2;
    std::string name = pos[2];
    auto target = paths::config_dir() / "shaman.json";
    std::error_code ec;
    if (!fs::is_regular_file(target, ec)) return std::cerr << "no user config at " << target.string() << "\n", 1;
    std::ifstream in(target);
    std::stringstream ss;
    ss << in.rdbuf();
    auto parsed = parse_jsonc(ss.str());
    if (!parsed) return std::cerr << "cannot update " << target.string() << ": " << parsed.error().message << "\n", 1;
    if (!parsed->is_object()) return std::cerr << target.string() << " is not a JSON object; refusing to overwrite\n", 1;
    Json root = std::move(*parsed);
    bool found = root.contains("mcp") && root["mcp"].is_object() && root["mcp"].contains(name);
    if (root.contains("memoryProviders")) {
      auto& mp = root["memoryProviders"];
      if (mp.is_array()) {
        for (auto& e : mp)
          if (e.is_object() && e.value("server", "") == name) found = true;
      } else if (mp.is_object() && mp.value("server", "") == name) {
        found = true;
      }
    }
    if (!found) return std::cerr << "no MCP server or memory provider named " << name << " in " << target.string() << "\n", 1;
    if (!args.has("write")) {
      std::cout << "would remove " << name << " from " << target.string() << " (re-run with --write)\n";
      return 0;
    }
    auto backup = target;
    backup += ".bak";
    fs::copy_file(target, backup, fs::copy_options::overwrite_existing, ec);
    if (root.contains("mcp") && root["mcp"].is_object()) root["mcp"].erase(name);
    if (root.contains("memoryProviders")) {
      auto& mp = root["memoryProviders"];
      if (mp.is_array()) {
        mp.erase(std::remove_if(mp.begin(), mp.end(),
                                [&](const Json& e) { return e.is_object() && e.value("server", "") == name; }),
                 mp.end());
      } else if (mp.is_object() && mp.value("server", "") == name)
        root.erase("memoryProviders");
    }
    std::ofstream out(target, std::ios::trunc);
    if (!out) return std::cerr << "cannot write " << target.string() << "\n", 1;
    out << root.dump(2) << "\n";
    if (!out) return std::cerr << "cannot write " << target.string() << "\n", 1;
    std::cout << "removed " << name << " from " << target.string() << "\n";
    return 0;
  }
  if (sub == "serve") return mcp::serve(app.config, app.root, app.tools, args.has("yolo"));
  if (sub == "list" || sub == "ls" || sub == "status") {
    if (app.config.mcp.empty()) std::cout << "no MCP servers configured (see README: Config)\n";
    for (auto& [name, cfg] : app.config.mcp) {
      std::string where = cfg.type == "remote" ? cfg.url : str::join(cfg.command, " ");
      std::string state = !cfg.enabled ? "disabled" : cfg.type == "remote" && mcp::oauth::has_tokens(name) ? "logged in" : "";
      auto client = cfg.enabled ? mcp::Client::connect(name, cfg) : Result<std::shared_ptr<mcp::Client>>(fail("disabled"));
      std::string status = client ? "connected" : client.error().message;
      if (client)
        if (auto tools = (*client)->list_tools()) status += std::format(", {} tools", tools->size());
      std::cout << std::format("  {:<14} {:<7} {}\n    {}{}\n", name, cfg.type, where, status, state.empty() ? "" : " · " + state);
    }
    if (!app.config.memory_providers.empty()) {
      std::cout << "shared memory:\n";
      for (auto& p : app.config.memory_providers)
        std::cout << std::format("  {:<14} datapack={} retrieve={} capture={} budget={}\n", p.server,
                                 p.datapack_id.empty() ? "(default)" : p.datapack_id, p.retrieve ? "on" : "off",
                                 p.capture ? "on" : "off", p.token_budget);
    }
    return 0;
  }
  if ((sub == "auth" || sub == "logout") && pos.size() > 2) {
    auto it = app.config.mcp.find(pos[2]);
    if (it == app.config.mcp.end()) return std::cerr << "no MCP server named " << pos[2] << "\n", 1;
    auto r = sub == "auth" ? mcp::oauth::login(pos[2], it->second) : mcp::oauth::logout(pos[2]);
    if (!r) return std::cerr << r.error().message << "\n", 1;
    std::cout << (sub == "auth" ? "Logged in to " : "Logged out of ") << pos[2] << "\n";
    return 0;
  }
  return std::cerr << "usage: shaman mcp list|status|add <name> [url] [--write]|remove <name> [--write]|auth <name>|logout <name>|serve\n", 2;
}

static Json read_plugin_manifest(const fs::path& dir) {
  std::ifstream in(dir / "plugin.json");
  if (!in) return Json::object();
  try {
    auto j = Json::parse(in);
    return j.is_object() ? j : Json::object();
  } catch (...) {
    return Json::object();
  }
}

static fs::path find_plugin_bundle(App& app, const std::string& name, Json* manifest = nullptr) {
  for (auto base : {paths::config_dir() / "plugins", app.root / ".shaman" / "plugins"}) {
    std::error_code ec;
    auto direct = base / name;
    if (fs::is_directory(direct, ec)) {
      if (manifest) *manifest = read_plugin_manifest(direct);
      return direct;
    }
    for (auto& e : fs::directory_iterator(base, ec)) {
      if (!e.is_directory(ec) || e.path().filename().string().ends_with(".removed")) continue;
      auto m = read_plugin_manifest(e.path());
      if (m.value("name", "") == name) {
        if (manifest) *manifest = m;
        return e.path();
      }
    }
  }
  return {};
}

int cmd_plugins(App& app, const Args& args) {
  auto& pos = args.positional;
  std::string sub = pos.size() > 1 ? pos[1] : "list";
  if (sub == "update") {
    if (pos.size() < 3) return std::cerr << "usage: shaman plugin update <name>\n", 2;
    Json manifest;
    auto dir = find_plugin_bundle(app, pos[2], &manifest);
    if (dir.empty()) return std::cerr << "no plugin bundle named " << pos[2] << "\n", 1;
    process::Options opts;
    opts.cwd = dir;
    opts.timeout = std::chrono::minutes(5);
    opts.separate_stderr = true;
    Result<process::Output> r = fail("no update command");
    if (manifest.contains("update") && manifest["update"].is_string())
      r = process::shell(manifest["update"].get<std::string>(), opts);
    else if (manifest.contains("update") && manifest["update"].is_array())
      r = process::run(manifest["update"].get<std::vector<std::string>>(), opts);
    else if (fs::exists(dir / ".git"))
      r = process::run({"git", "pull", "--ff-only"}, opts);
    else
      return std::cerr << "plugin " << pos[2] << " is not updateable in place (no update command and no .git checkout)\n", 1;
    if (!r) return std::cerr << "plugin update failed: " << r.error().message << "\n", 1;
    std::cout << r->output;
    if (!r->error.empty()) std::cerr << r->error;
    if (r->exit_code != 0) return std::cerr << "plugin update exited " << r->exit_code << "\n", 1;
    std::cout << "plugin " << pos[2] << " updated (or already current)\n";
    return 0;
  }
  if (sub == "remove") {
    if (pos.size() < 3) return std::cerr << "usage: shaman plugin remove <name> [--write]\n", 2;
    auto dir = find_plugin_bundle(app, pos[2]);
    if (dir.empty()) return std::cerr << "no plugin bundle named " << pos[2] << "\n", 1;
    if (!args.has("write")) {
      std::cout << "would remove " << pos[2] << " (" << dir.string() << ") — re-run with --write\n";
      return 0;
    }
    auto target = dir;
    target += ".removed";
    std::error_code ec;
    if (fs::exists(target, ec)) return std::cerr << target.string() << " already exists; remove it first\n", 1;
    fs::rename(dir, target, ec);
    if (ec) return std::cerr << "cannot remove plugin bundle: " << ec.message() << "\n", 1;
    std::cout << "removed " << pos[2] << " (moved aside to " << target.string() << ")\n";
    return 0;
  }
  if (sub != "list" && sub != "ls" && sub != "status") {
    std::cerr << "usage: shaman plugin list|update <name>|remove <name> [--write]\n";
    return 2;
  }
  if (app.plugins.empty()) std::cout << "no plugins loaded (see docs/PLUGINS.md)\n";
  for (auto& p : app.plugins.plugins()) {
    if (auto* proc = dynamic_cast<plugin::ProcessPlugin*>(p.get())) {
      std::cout << "  " << proc->name();
      if (!proc->version().empty()) std::cout << " " << proc->version();
      std::cout << " tools=" << proc->tools().size() << " " << proc->dir().string() << "\n";
    } else {
      std::cout << "  " << p->name() << "\n";
    }
  }
  return 0;
}

int cmd_pr(App& app, const Options& o, const Args& args) {
  if (args.positional.size() < 2) return std::cerr << "usage: shaman pr <number>\n", 2;
  auto n = args.positional[1];
  if (!process::which("gh")) return std::cerr << "shaman pr needs the GitHub CLI (gh)\n", 1;
  auto co = process::shell("gh pr checkout " + n, {.cwd = app.root, .timeout = std::chrono::minutes(2)});
  if (!co || co->exit_code != 0) return std::cerr << "gh pr checkout failed:\n" << (co ? co->output : co.error().message) << "\n", 1;
  auto view = process::shell("gh pr view " + n + " --json title,body,url -q '.title + \"\\n\" + .url + \"\\n\\n\" + .body'",
                             {.cwd = app.root, .timeout = std::chrono::seconds(30)});
  std::string prompt = std::format("I checked out pull request #{}.\n\n{}\nStart by summarising what it changes (git diff against its base) "
                                   "and wait for my instructions.",
                                   n, view ? view->output : "");
  if (!stdin_is_tty() || o.plain) return cmd_run(app, o, prompt);
  return tui::run(app, {o.model, o.agent, std::nullopt, prompt, false, o.yolo});
}

}  // namespace shaman::cli
