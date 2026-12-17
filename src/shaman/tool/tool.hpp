#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "shaman/core/json.hpp"
#include "shaman/core/result.hpp"
#include "shaman/llm/message.hpp"
#include "shaman/core/process.hpp"
#include "shaman/permission/permission.hpp"

namespace shaman::tool {

namespace fs = std::filesystem;

struct Todo {
  std::string id, content, status, priority;  // status: pending|in_progress|completed|cancelled
};

struct Question {
  std::string question;
  std::vector<std::string> options;  // empty = free-form answer
  bool multiple = false;
};

class Registry;

// Everything a tool may touch during one call. Owned by the session runner.
struct Context {
  fs::path root;                 // project root; paths resolve against it
  std::string session_id;
  permission::Gate* gate = nullptr;
  std::atomic<bool>* cancel = nullptr;
  std::set<fs::path>* read_files = nullptr;  // edit/write require a prior read
  std::vector<Todo>* todos = nullptr;
  // Runs a subagent to completion and returns its final answer.
  std::function<Result<std::string>(const std::string& agent, const std::string& prompt)> subagent;
  // Background subagents: start returns an id; result(id, wait) returns the answer or "still running".
  std::function<Result<std::string>(const std::string& agent, const std::string& prompt)> subagent_start;
  std::function<Result<std::string>(const std::string& id, bool wait)> subagent_result;
  // Language-server diagnostics for a file that was just written ("" if none).
  std::function<std::string(const fs::path&)> diagnostics;
  // Language-server queries for the lsp tool: op is hover|definition|references|symbols|diagnostics.
  std::function<Result<std::string>(const std::string& op, const fs::path&, int line, int column)> lsp;
  // Ask the user; unset when nobody can answer (run without a TTY, subagents).
  std::function<Result<std::string>(const Question&)> question;
  // Background shell jobs started by `bash` with background=true.
  std::map<std::string, std::shared_ptr<process::Background>>* jobs = nullptr;
  const Registry* tools = nullptr;  // for batch
  // When set, bash commands run through this (the OS sandbox): command + cwd -> command line to run.
  std::function<Result<std::string>(const std::string&, const fs::path&)> sandbox;
  // Hand the rest of the turn to another agent, optionally changing the permission mode (plan_exit).
  std::function<void(const std::string& agent, const std::string& mode)> switch_agent;
  // Last field: positional initializers elsewhere fill the ones above.
  // Modification time when a tool last read or wrote each file: write refuses to clobber changes
  // made since (by the user, a formatter, another agent).
  // Read tools run in parallel threads, so the map is locked.
  struct Seen {
    std::mutex mu;
    std::map<fs::path, fs::file_time_type> times;
  };
  Seen* seen = nullptr;
  void mark_read(const fs::path& p) const {
    if (read_files) read_files->insert(p);
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (!seen || ec) return;
    std::lock_guard lock(seen->mu);
    seen->times[p] = t;
  }
  bool changed_since_read(const fs::path& p) const {
    if (!seen) return false;
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    std::lock_guard lock(seen->mu);
    auto it = seen->times.find(p);
    return it != seen->times.end() && !ec && t != it->second;
  }

  bool permit(std::string permission, std::string subject, std::string title) const;
  // Resolve a user/model supplied path; asks before leaving the project.
  Result<fs::path> path(const std::string& p) const;
};

struct Output {
  std::string text;
  bool is_error = false;
  std::string title;  // one-line summary for the UI ("Read src/main.cpp")
  std::vector<llm::ImagePart> images;  // e.g. read on a PNG: shown to vision models
  std::string diff;                    // unified diff of file changes, for display (not sent to the model)
};

// Rename parameters a model got nearly right (path or file_path for filePath, old_string for oldString,
// line_start for offset) to the tool's own names. Anything the tool already knows is left alone.
Json adapt_input(const Json& schema, Json input);
// The schema with "filePath" called "path", for models that write that whatever the schema says (gpt-oss), since
// some providers reject the call before we see it. adapt_input turns the name back.
Json path_schema(Json schema);
// For a failed call: which required parameters were missing and which were sent ("" if none missing).
std::string missing_params(const Json& schema, const Json& input);

inline Output error(std::string msg) { return {std::move(msg), true, ""}; }

class Tool {
 public:
  virtual ~Tool() = default;
  virtual std::string name() const = 0;
  virtual std::string description() const = 0;
  virtual Json schema() const = 0;  // JSON Schema for the input object
  virtual Output run(const Json& input, Context& ctx) = 0;

  llm::ToolSpec spec() const { return {name(), description(), schema()}; }
};

class Registry {
 public:
  void add(std::unique_ptr<Tool> tool);
  Tool* find(const std::string& name) const;
  std::vector<Tool*> all() const;

 private:
  std::map<std::string, std::unique_ptr<Tool>> tools_;
};

// read, write, edit, multiedit, apply_patch, list, glob, grep, bash, bash_output,
// bash_kill, webfetch, websearch, http, todowrite, todoread, task, skill, lsp,
// question, batch, notebook_edit, memory
void register_builtins(Registry& registry, const fs::path& root);

// Cap tool output so one call can't blow the context window.
std::string truncate(std::string text, size_t max_lines = 2000, size_t max_bytes = 50 * 1024);

}  // namespace shaman::tool
