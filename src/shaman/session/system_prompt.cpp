#include "shaman/session/system_prompt.hpp"

#include <fstream>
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
                          const std::string& model_ref) {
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
  for (auto name : {"SHAMAN.md", "AGENTS.md"})
    if (fs::is_regular_file(root / name, ec)) {
      files.push_back(root / name);
      break;  // first match wins
    }
  if (fs::is_regular_file(paths::config_dir() / "AGENTS.md", ec)) files.push_back(paths::config_dir() / "AGENTS.md");
  for (auto& extra : config.instructions) files.push_back(paths::resolve(root, extra));

  // Project memory written by the memory tool.
  if (fs::is_regular_file(root / ".shaman" / "MEMORY.md", ec)) files.push_back(root / ".shaman" / "MEMORY.md");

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
