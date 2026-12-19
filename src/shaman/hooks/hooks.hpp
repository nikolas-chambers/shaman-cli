#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "shaman/core/json.hpp"

namespace shaman::hooks {

// Shell commands the user runs at points in the agent loop, configured under "hooks":
//
//   "hooks": {
//     "PreToolUse":  [{"matcher": "bash|write", "command": "./scripts/guard.sh", "timeout": 30}],
//     "PostToolUse": [{"matcher": "edit|write", "command": "npx eslint --fix \"$SHAMAN_FILE\""}],
//     "UserPromptSubmit": [{"command": "cat .shaman/context.md"}],
//     "Stop": [{"command": "make -q test || { echo 'tests fail' >&2; exit 2; }"}]
//   }
//
// Each command gets the event as JSON on stdin (and SHAMAN_* environment variables). Exit 0 lets things
// proceed (for UserPromptSubmit and SessionStart, stdout is added to the model's context; a PreToolUse hook's
// JSON additionalContext is added to the tool's result); exit 2 blocks,
// and stderr says why: the tool call is refused, the prompt is rejected, or for Stop the agent keeps
// working. Any other exit code is reported and ignored. A command may also print
// {"decision": "block", "reason": "..."} on stdout instead of exiting 2.
enum class Event { pre_tool_use, post_tool_use, user_prompt_submit, stop, session_start, notification,
                   pre_compact, subagent_stop, session_end };

const char* name(Event e);

struct Outcome {
  bool block = false;
  std::string reason;               // why it blocked (stderr or JSON reason)
  std::string context;              // stdout from UserPromptSubmit / SessionStart hooks
  std::string message;              // JSON "systemMessage": shown to the user, not sent to the model
  std::vector<std::string> errors;  // hooks that failed without blocking
};

class Hooks {
 public:
  Hooks() = default;
  Hooks(const Json& config, std::filesystem::path root);
  bool empty() const { return entries_.empty(); }
  bool has(Event e) const;
  // One line per configured hook, "Event  matcher  command", for /hooks and /status.
  std::vector<std::string> describe() const {
    std::vector<std::string> out;
    for (auto& e : entries_)
      out.push_back(std::string(name(e.event)) + "  " + (e.matcher.empty() ? "*" : e.matcher) + "  " +
                    (e.command.size() > 80 ? e.command.substr(0, 77) + "..." : e.command));
    return out;
  }

  // `subject` is what the matcher is tested against (the tool name for tool events).
  Outcome run(Event e, const std::string& session_id, const std::string& subject, Json payload) const;

 private:
  struct Entry {
    Event event;
    std::string matcher;  // regex; empty or "*" matches everything
    std::string command;
    int timeout_s = 60;
  };
  std::vector<Entry> entries_;
  std::filesystem::path root_;
};

}  // namespace shaman::hooks
