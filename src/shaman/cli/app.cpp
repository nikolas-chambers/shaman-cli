#include "shaman/cli/app.hpp"

#include "shaman/core/log.hpp"
#include "shaman/core/paths.hpp"

namespace shaman::cli {

Result<std::unique_ptr<App>> App::create(const std::filesystem::path& cwd, bool with_runtime, bool with_plugins) {
  auto app = std::make_unique<App>();
  app->cwd = cwd;
  app->root = paths::project_root(cwd);
  auto cfg = Config::load(cwd, app->root);
  if (!cfg) return std::unexpected(cfg.error());
  app->config = std::move(*cfg);
  app->auth = std::make_unique<auth::Store>(auth::Store::default_path());
  app->agents = std::make_unique<agent::Registry>(app->config, app->root);
  tool::register_builtins(app->tools, app->root);
  app->lsp = std::make_unique<lsp::Manager>(app->config, app->root);
  app->hooks = hooks::Hooks(app->config.raw.value("hooks", Json::object()), app->root);
  if (with_runtime) app->mcp = mcp::load(app->config, app->tools);
  if (with_runtime || with_plugins) app->plugins.load(app->config, app->root, app->tools);
  // Plugins load before the provider registry so their curated model
  // enrichments land over the built-in catalog and under user config.
  app->providers = std::make_unique<provider::Registry>(
      app->config, *app->auth, (with_runtime || with_plugins) ? app->plugins.model_enrichments() : Json::array());
  app->store = std::make_unique<session::Store>(paths::data_dir() / "projects" / paths::project_id(app->root) / "sessions");
  app->usage = std::make_unique<usage::Tracker>(paths::data_dir() / "usage.json");
  log::debug(log::Cat::session, "project {} -> {}", app->root.string(), app->store->dir().string());
  return app;
}

std::vector<command::Command> App::commands() const {
  auto all = command::discover(config, root);
  for (auto& c : mcp::prompt_commands(mcp)) all.push_back(std::move(c));
  return all;
}

session::Services App::services(permission::Asker asker, std::atomic<bool>* cancel, bool allow_all,
                                std::function<Result<std::string>(const tool::Question&)> question) {
  session::Services s{root, &config, providers.get(), agents.get(), &tools, store.get(), std::move(asker), cancel, allow_all,
                      lsp.get(), &plugins, std::move(question), nullptr, usage.get(), &mcp};
  s.cwd = cwd;
  if (!hooks.empty()) s.hooks = &hooks;
  return s;
}

}  // namespace shaman::cli
