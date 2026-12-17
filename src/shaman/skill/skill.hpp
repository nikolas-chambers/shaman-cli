#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace shaman::skill {

// A skill is a folder with a SKILL.md: front matter (name, description) and
// instructions, plus any scripts, templates or references it mentions. The
// model sees names and descriptions and loads one with the `skill` tool when
// relevant, so skills cost no context until used.
//
// Sources, later overriding earlier:
//   built-in skills compiled into shaman (skills/ in the source tree), unpacked
//     to $XDG_CACHE_HOME/shaman/skills/<content-hash>/ so their scripts can run
//   ~/.agents/skills/** and ~/.claude/skills/** (cross-tool standards)
//   $XDG_CONFIG_HOME/shaman/skills/**/SKILL.md
//   <project>/.agents/skills/** and <project>/.claude/skills/**
//   <project>/.shaman/skills/**/SKILL.md
// Folders are searched up to 4 levels deep, so skills can be grouped.
struct Skill {
  std::string name;
  std::string description;
  std::filesystem::path dir;
  std::string body;
  std::string source;  // "built-in" or the SKILL.md path
};

// Cached per project root; cheap to call repeatedly.
const std::vector<Skill>& discover(const std::filesystem::path& project_root);

// One line per skill: its name and the first sentence of its description, cut short.
std::string summary(const Skill& s);
// The skill tool's description for a request: the skills whose name it mentions (or that "skill" asks for), the
// others by name only. "" when nothing matches, so the tool need not be sent.
std::string matching(const std::vector<Skill>& skills, std::string_view request);

}  // namespace shaman::skill

namespace shaman::embedded {
struct SkillFile {
  std::string_view skill, path, data;
};
const std::vector<SkillFile>& skill_files();
}  // namespace shaman::embedded
