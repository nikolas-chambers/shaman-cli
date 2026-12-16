#include "shaman/plugin/plugin.hpp"

#include "shaman/core/log.hpp"
#include "shaman/core/paths.hpp"
#include "shaman/core/strings.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include "shaman/version.hpp"

namespace shaman::plugin {
using namespace std::chrono_literals;

Result<std::shared_ptr<ProcessPlugin>> ProcessPlugin::start(const std::vector<std::string>& command, const fs::path& root) {
  auto child = process::Child::spawn(command, {{"SHAMAN_PROJECT", root.string()}});
  if (!child) return std::unexpected(child.error());
  auto p = std::shared_ptr<ProcessPlugin>(new ProcessPlugin(std::move(*child)));
  auto init = p->call("initialize", {{"version", kVersion}, {"protocol", 1}, {"root", root.string()}}, 10s);
  if (!init) return std::unexpected(init.error());
  p->name_ = init->value("name", command.back());
  p->hooks_ = init->value("hooks", std::vector<std::string>{});
  p->tools_ = init->value("tools", std::vector<Json>{});
  // Like admission webhooks: a gate that cannot answer blocks unless the plugin opts out.
  p->fail_closed_ = init->value("failurePolicy", "fail") != "ignore";
  if (auto t = init->find("timeout"); t != init->end() && t->is_number())
    p->gate_timeout_ = std::chrono::milliseconds(int64_t(std::clamp(t->get<double>(), 1.0, 30.0) * 1000));
  log::debug(log::Cat::agent, "plugin {}: hooks {} tools {}", p->name_, Json(p->hooks_).dump(), p->tools_.size());
  return p;
}

Result<Json> ProcessPlugin::call(const std::string& method, const Json& params, std::chrono::milliseconds timeout) {
  std::lock_guard lock(mu_);
  int id = next_id_++;
  Json msg = {{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}};
  log::debug(log::Cat::agent, "plugin {} -> {}", name_, msg.dump().substr(0, 300));
  if (auto r = child_.write_line(msg.dump()); !r) return std::unexpected(r.error());
  // One deadline for the whole call: a plugin printing junk must not keep it open forever.
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (true) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
    auto line = left.count() > 0 ? child_.read_line(left) : Result<std::optional<std::string>>(std::nullopt);
    if (!line) return std::unexpected(line.error());
    if (!*line) return fail("plugin " + name_ + ": timed out on " + method);
    Json reply;
    try {
      reply = Json::parse(**line);
    } catch (...) {
      continue;  // plugins may print junk; ignore non-JSON lines
    }
    if (!reply.is_object()) continue;  // e.g. a debug print of a number: value() would throw
    log::debug(log::Cat::agent, "plugin {} <- {}", name_, reply.dump().substr(0, 300));
    auto rid = reply.find("id");
    if (rid == reply.end() || !rid->is_number_integer() || rid->get<int>() != id) continue;
    if (auto e = reply.find("error"); e != reply.end()) {
      auto text = e->is_object() ? e->value("message", "error") : e->is_string() ? e->get<std::string>() : e->dump();
      return fail("plugin " + name_ + ": " + text);
    }
    return reply.value("result", Json::object());
  }
}

bool ProcessPlugin::wants(const std::string& hook) const {
  return std::ranges::find(hooks_, hook) != hooks_.end() || std::ranges::find(hooks_, "*") != hooks_.end();
}

void ProcessPlugin::tool_before(ToolBefore& ev) {
  if (!wants("tool.before")) return;
  auto r = call("tool.before", {{"session", ev.session}, {"tool", ev.tool}, {"input", ev.input}}, gate_timeout_);
  if (!r) {
    log::warn(r.error().message);
    if (fail_closed_)
      ev.block = "plugin " + name_ + " could not check this call (" + r.error().message +
                 "), so it is blocked; the plugin can set failurePolicy \"ignore\" to allow calls instead";
    return;
  }
  if (r->contains("input") && (*r)["input"].is_object()) ev.input = (*r)["input"];
  if (auto b = r->find("block"); b != r->end() && b->is_string()) ev.block = b->get<std::string>();
}

void ProcessPlugin::tool_after(ToolAfter& ev) {
  if (!wants("tool.after")) return;
  auto r = call("tool.after", {{"session", ev.session}, {"tool", ev.tool}, {"input", ev.input},
                               {"output", ev.output}, {"is_error", ev.is_error}}, 10s);
  if (!r) return log::warn(r.error().message);
  if (auto o = r->find("output"); o != r->end() && o->is_string()) ev.output = o->get<std::string>();
}

std::optional<permission::Action> ProcessPlugin::permission_ask(const permission::Request& req) {
  if (!wants("permission.ask")) return std::nullopt;
  auto r = call("permission.ask", {{"permission", req.permission}, {"subject", req.subject}, {"title", req.title}}, 10s);
  if (!r) return log::warn(r.error().message), std::nullopt;
  auto a = r->value("action", "");
  if (a == "allow") return permission::Action::allow;
  if (a == "deny") return permission::Action::deny;
  return std::nullopt;
}

void ProcessPlugin::chat_system(const std::string& agent, std::string& system) {
  if (!wants("chat.system")) return;
  auto r = call("chat.system", {{"agent", agent}, {"system", system}}, 10s);
  if (r && r->contains("system")) system = (*r)["system"].get<std::string>();
}

void ProcessPlugin::chat_message(const std::string& session, std::string& text) {
  if (!wants("chat.message")) return;
  auto r = call("chat.message", {{"session", session}, {"text", text}}, 10s);
  if (r && r->contains("text")) text = (*r)["text"].get<std::string>();
}

Json ProcessPlugin::models_enrich() {
  if (!wants("models.enrich")) return Json::array();
  auto r = call("models.enrich", Json::object(), 10s);
  if (!r) {
    log::warn(r.error().message);
    return Json::array();
  }
  if (r->is_array()) return *r;
  if (r->contains("models") && (*r)["models"].is_array()) return (*r)["models"];
  log::warn(std::format("plugin {}: models.enrich must return an array", name_));
  return Json::array();
}

void ProcessPlugin::event(const std::string& type, const Json& data) {
  if (!wants("event") && !wants(type)) return;
  std::lock_guard lock(mu_);
  child_.write_line(Json{{"jsonrpc", "2.0"}, {"method", "event"}, {"params", {{"type", type}, {"data", data}}}}.dump());
}

namespace {

class PluginTool final : public tool::Tool {
 public:
  PluginTool(std::shared_ptr<ProcessPlugin> p, Json spec, std::string remote_name = "")
      : plugin_(std::move(p)), spec_(std::move(spec)), remote_name_(remote_name.empty() ? spec_.value("name", "") : std::move(remote_name)) {}
  std::string name() const override { return spec_.value("name", ""); }
  std::string description() const override { return spec_.value("description", ""); }
  Json schema() const override { return spec_.value("parameters", Json{{"type", "object"}, {"properties", Json::object()}}); }
  tool::Output run(const Json& input, tool::Context& ctx) override {
    if (!ctx.permit(spec_.value("permission", "plugin"), name(), plugin_->name() + ": " + name()))
      return tool::error("permission denied");
    auto r = plugin_->call("tool.call", {{"name", remote_name_}, {"input", input}, {"session", ctx.session_id},
                                         {"root", ctx.root.string()}}, std::chrono::minutes(10));
    if (!r) return tool::error(r.error().message);
    return {tool::truncate(r->value("output", "")), r->value("is_error", false), r->value("title", name())};
  }

 private:
  std::shared_ptr<ProcessPlugin> plugin_;
  Json spec_;
  std::string remote_name_;
};

}  // namespace

void Host::add(std::shared_ptr<Hooks> hooks) { hooks_.push_back(std::move(hooks)); }

namespace {

struct PendingPlugin {
  std::vector<std::string> command;
  fs::path dir;
  std::string version;
};

std::string resolve_entry(const fs::path& dir, const std::string& entry) {
  fs::path p(entry);
  return p.is_absolute() ? p.string() : (dir / p).lexically_normal().string();
}

bool load_bundle(const fs::path& dir, PendingPlugin& out) {
  auto manifest_path = dir / "plugin.json";
  std::error_code ec;
  if (!fs::is_regular_file(manifest_path, ec)) return false;
  std::ifstream in(manifest_path);
  if (!in) return false;
  Json m;
  try {
    m = Json::parse(in);
  } catch (...) {
    log::warn("plugin bundle " + dir.string() + ": invalid plugin.json");
    return false;
  }
  if (!m.is_object()) return false;
  out.dir = dir;
  out.version = m.value("version", "");
  auto from_value = [&](const Json& v) -> std::vector<std::string> {
    std::vector<std::string> cmd;
    if (v.is_string()) {
      auto e = resolve_entry(dir, v.get<std::string>());
      if (fs::is_regular_file(e, ec)) cmd = {e};
    } else if (v.is_array()) {
      for (auto& part : v) {
        if (!part.is_string()) continue;
        auto e = part.get<std::string>();
        bool looks_path = e.find('/') != std::string::npos || e.ends_with(".py") || e.ends_with(".sh") ||
                          e.ends_with(".js") || e.ends_with(".ts");
        cmd.push_back(looks_path ? resolve_entry(dir, e) : e);
      }
    }
    return cmd;
  };
  for (auto key : {"command", "main", "server", "entrypoint"}) {
    if (m.contains(key)) out.command = from_value(m[key]);
    if (!out.command.empty()) break;
  }
  if (out.command.empty()) log::warn("plugin bundle " + dir.string() + ": no main/command entrypoint");
  return !out.command.empty();
}

std::string tool_prefix(const std::string& plugin_name) {
  std::string p = plugin_name;
  for (char& c : p)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') c = '_';
  return p;
}

}  // namespace

void Host::load(const Config& config, const fs::path& root, tool::Registry& tools) {
  std::vector<PendingPlugin> pending;
  for (auto& entry : config.raw.value("plugin", Json::array())) {
    if (entry.is_string()) {
      auto path = paths::resolve(root, entry.get<std::string>());
      PendingPlugin bundle;
      std::error_code ec;
      if (fs::is_directory(path, ec) && load_bundle(path, bundle)) {
        pending.push_back(std::move(bundle));
      } else {
        pending.push_back({{path.string()}, {}, ""});
      }
    } else if (entry.is_object()) {
      std::string dir_value;
      if (entry.contains("path") && entry["path"].is_string()) dir_value = entry["path"].get<std::string>();
      else if (entry.contains("dir") && entry["dir"].is_string()) dir_value = entry["dir"].get<std::string>();
      if (!dir_value.empty()) {
        auto dir = paths::resolve(root, dir_value);
        PendingPlugin bundle;
        if (load_bundle(dir, bundle)) pending.push_back(std::move(bundle));
        else if (fs::is_regular_file(dir)) pending.push_back({{dir.string()}, {}, ""});
      } else if (entry.contains("command")) {
        auto cmd = entry["command"].get<std::vector<std::string>>();
        if (!cmd.empty()) pending.push_back({cmd, {}, ""});
      }
    }
  }
  for (auto dir : {paths::config_dir() / "plugins", root / ".shaman" / "plugins"}) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec)) {
      if (e.is_directory(ec) && e.path().filename().string().ends_with(".removed")) continue;
      if (e.is_directory(ec)) {
        PendingPlugin bundle;
        if (load_bundle(e.path(), bundle)) pending.push_back(std::move(bundle));
        continue;
      }
      auto perms = e.status(ec).permissions();
      bool exec = (perms & fs::perms::owner_exec) != fs::perms::none;
      if (e.is_regular_file(ec) && exec) pending.push_back({{e.path().string()}, {}, ""});
    }
  }
  for (auto& item : pending) {
    auto& cmd = item.command;
    auto p = ProcessPlugin::start(cmd, root);
    if (!p) {
      log::warn("plugin " + cmd.front() + ": " + p.error().message);
      continue;
    }
    (*p)->set_info(item.version, item.dir);
    auto prefix = tool_prefix((*p)->name());
    for (auto& spec : (*p)->tools()) {
      auto remote_name = spec.value("name", "");
      if (remote_name.empty()) continue;
      auto advertised = spec;
      if (!prefix.empty() && remote_name.rfind(prefix + "_", 0) != 0) advertised["name"] = prefix + "_" + remote_name;
      tools.add(std::make_unique<PluginTool>(*p, advertised, remote_name));
    }
    add(*p);
  }
}

void Host::tool_before(ToolBefore& ev) {
  for (auto& h : hooks_) {
    h->tool_before(ev);
    if (ev.block) return;
  }
}
void Host::tool_after(ToolAfter& ev) {
  for (auto& h : hooks_) h->tool_after(ev);
}
std::optional<permission::Action> Host::permission_ask(const permission::Request& req) {
  for (auto& h : hooks_)
    if (auto a = h->permission_ask(req)) return a;
  return std::nullopt;
}
void Host::chat_system(const std::string& agent, std::string& system) {
  for (auto& h : hooks_) h->chat_system(agent, system);
}
void Host::chat_message(const std::string& session, std::string& text) {
  for (auto& h : hooks_) h->chat_message(session, text);
}
void Host::event(const std::string& type, const Json& data) {
  for (auto& h : hooks_) h->event(type, data);
}
Json Host::model_enrichments() {
  Json out = Json::array();
  for (auto& h : hooks_) {
    auto v = h->models_enrich();
    if (v.is_array())
      for (auto& e : v) out.push_back(e);
  }
  return out;
}

}  // namespace shaman::plugin
