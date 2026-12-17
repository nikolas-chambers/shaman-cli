#include "shaman/session/system_prompt.hpp"

#include <fstream>
#include <set>
#include <sstream>

#include "shaman/agent/prompts.hpp"
#include "shaman/core/log.hpp"
#include "shaman/core/paths.hpp"

namespace shaman::session {
namespace fs = std::filesystem;

static std::string platform() {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "macos";
#else
  return "linux";
#endif
}

std::string system_prompt(const agent::Agent& agent, const Config& config, const fs::path& root,
                          const std::string& model_ref, const fs::path& cwd) {
  std::string out;
  (void)model_ref;  // intentionally excluded from the cached prefix
  if (agent.mode != agent::Mode::subagent) out += agent::prompts::base;
  if (!agent.prompt.empty()) out += (out.empty() ? "" : "\n\n") + agent.prompt;

  // Keep this prefix byte-stable for prompt caching: no date or model here.
  std::error_code ec;
  out += std::string("\n\n<env>\nworking directory: ") + root.string() +
         "\ngit repository: " + (fs::exists(root / ".git", ec) ? "yes" : "no") +
         "\nplatform: " + platform() + "\n</env>";

  std::vector<fs::path> files;
  std::set<std::string> seen_files;
  auto add_file = [&](const fs::path& p) {
    auto key = p.lexically_normal().generic_string();
    if (seen_files.insert(key).second) files.push_back(p);
  };
  auto add_dir_instructions = [&](const fs::path& dir) {
    for (auto name : {"SHAMAN.md", "AGENTS.md"}) {
      auto p = dir / name;
      if (fs::is_regular_file(p, ec)) {
        add_file(p);
        break;  // first match wins in this directory
      }
    }
  };
  std::vector<fs::path> chain;
  auto start = fs::absolute(cwd.empty() ? root : cwd, ec);
  if (ec || !paths::within(root, start)) {
    chain.push_back(root);
  } else {
    auto rel = start.lexically_relative(root);
    auto cur = root;
    chain.push_back(cur);
    for (const auto& part : rel) {  // libc++ path iterators yield temporaries
      if (part.empty() || part == ".") continue;
      cur /= part;
      chain.push_back(cur);
    }
  }
  for (auto& dir : chain) add_dir_instructions(dir);
  if (fs::is_regular_file(paths::config_dir() / "AGENTS.md", ec)) add_file(paths::config_dir() / "AGENTS.md");
  for (auto& extra : config.instructions) add_file(paths::resolve(root, extra));

  // Project memory written by the memory tool.
  if (fs::is_regular_file(root / ".shaman" / "MEMORY.md", ec)) add_file(root / ".shaman" / "MEMORY.md");

  for (auto& f : files) {
    std::ifstream in(f);
    if (!in) {
      log::warn("instructions file not found: " + f.string());
      continue;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    log::debug(log::Cat::agent, "instructions: {}", f.string());
    out += std::format("\n\nInstructions from {}:\n{}", f.string(), ss.str());
  }
  return out;
}

}  // namespace shaman::session
