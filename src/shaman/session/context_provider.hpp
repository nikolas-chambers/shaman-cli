#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "shaman/config/config.hpp"
#include "shaman/core/json.hpp"
#include "shaman/mcp/mcp.hpp"
#include "shaman/permission/permission.hpp"
#include "shaman/session/store.hpp"

namespace shaman::context {

// Format an MCP tool/search payload (Meko-shaped buckets or generic results)
// as a bounded list of snippets. Pure helper for tests/reuse.
std::string format_mcp_result(const Json& payload, std::string_view source, size_t max_chars);

// One prompt's view over the configured shared-memory providers. Retrieval is
// injected as untrusted external context; capture records completed turns.
class Session {
 public:
  Session(const std::vector<MemoryProviderConfig>& providers,
          const std::vector<std::shared_ptr<mcp::Client>>* clients, bool redact_secrets = true);

  bool empty() const { return providers_.empty(); }
  bool capture_enabled() const;
  bool last_retrieval_failed() const { return last_retrieval_failed_; }
  std::string retrieve(const session::Info& session, std::string_view query, permission::Gate* gate);
  bool remember(const session::Info& session, std::string_view text, permission::Gate* gate);
  bool capture(const session::Info& session, std::string_view user, std::string_view assistant,
               std::string_view seed, permission::Gate* gate, const llm::Usage* usage = nullptr,
               std::string_view model_name = "");

 private:
  struct Provider {
    MemoryProviderConfig cfg;
    std::shared_ptr<mcp::Client> client;
    std::string conversation_id;
    bool create_tried = false;
  };

  std::string clean(std::string text) const;
  bool denied(const Provider& provider, const std::string& tool, permission::Gate* gate) const;
  bool ensure_conversation(Provider& provider, const session::Info& session, permission::Gate* gate);
  Result<Json> call_tool(Provider& provider, const std::string& tool, const Json& arguments, permission::Gate* gate);

  std::vector<Provider> providers_;
  bool redact_ = true;
  bool last_retrieval_failed_ = false;
};

}  // namespace shaman::context
