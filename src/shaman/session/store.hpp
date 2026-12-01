#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "shaman/core/result.hpp"
#include "shaman/llm/message.hpp"

namespace shaman::session {

namespace fs = std::filesystem;

struct Info {
  std::string id;
  std::string title;
  std::string agent;
  std::string model;
  std::string parent_id;  // set for subagent sessions
  int64_t created = 0;
  int64_t updated = 0;
  llm::Usage usage;       // cumulative
  double cost = 0;
  std::vector<std::string> snapshots;  // git tree ids, one per user turn, for /undo
  std::string goal;                    // /goal: keep working until this is verified done
  std::vector<size_t> turn_starts;     // message index where each user turn began (parallel to snapshots)
  std::vector<llm::Message> redo_messages;  // state before the last /revert, for /redo
  std::vector<std::string> redo_snapshots;
  std::vector<size_t> redo_turn_starts;
  std::string redo_files;              // git tree of the worktree before the revert
};

// Sessions live under $XDG_DATA_HOME/shaman/projects/<project-id>/sessions/<id>/:
//   info.json       metadata, rewritten atomically
//   messages.jsonl  one message per line, append-only (a crash loses at most
//                   the line being written, never the session)
class Store {
 public:
  explicit Store(fs::path dir) : dir_(std::move(dir)) {}

  Result<Info> create(std::string agent, std::string model, std::string parent_id = "");
  Result<Info> get(const std::string& id) const;
  Result<void> save(const Info& info) const;
  Result<void> append(const std::string& id, const llm::Message& m) const;
  Result<std::vector<llm::Message>> messages(const std::string& id) const;
  Result<void> replace_messages(const std::string& id, const std::vector<llm::Message>& ms) const;
  std::vector<Info> list() const;  // newest first, top-level only
  std::vector<Info> list_archived() const;
  std::optional<Info> latest() const;
  Result<void> archive(const std::string& id) const;
  Result<void> unarchive(const std::string& id) const;
  const fs::path& dir() const { return dir_; }
  fs::path archive_dir() const { return dir_.parent_path() / "archive"; }

 private:
  fs::path dir_;
};

Json to_json(const Info& i);
Info info_from_json(const Json& j);

}  // namespace shaman::session
