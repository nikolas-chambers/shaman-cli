#include "shaman/tool/tool.hpp"

#include <algorithm>
#include <cctype>

#include "shaman/core/paths.hpp"
#include "shaman/core/strings.hpp"

namespace shaman::tool {

bool Context::permit(std::string permission, std::string subject, std::string title) const {
  if (!gate) return true;
  return gate->check({std::move(permission), std::move(subject), std::move(title)});
}

Result<fs::path> Context::path(const std::string& p) const {
  if (p.empty()) return fail("path is required");
  auto resolved = paths::resolve(root, p);
  std::error_code ec;
  auto canonical = fs::weakly_canonical(resolved, ec);
  if (!ec) resolved = canonical;  // a symlink inside the project must not escape the root
  if (!paths::within(root, resolved) && resolved != root &&
      !permit("external_directory", resolved.string(), "Access outside project: " + resolved.string()))
    return fail("access outside the project was denied: " + resolved.string());
  return resolved;
}

Json adapt_input(const Json& schema, Json input) {
  if (!input.is_object()) return input;
  const Json props = schema.value("properties", Json::object());
  static const std::vector<std::vector<std::string>> same = {
      {"filePath", "path", "file_path", "file", "filename"},
      {"path", "dir", "directory", "dir_path"},
      {"offset", "line_start", "start_line"},
      {"pattern", "query", "regex"},
      {"command", "cmd"},
  };
  auto camel = [](const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i] == '_' && i + 1 < s.size()) out += char(std::toupper(static_cast<unsigned char>(s[++i])));
      else out += s[i];
    }
    return out;
  };
  Json out = Json::object();
  for (auto& [key, value] : input.items()) {
    std::string name = key;
    if (!props.contains(key)) {
      if (auto c = camel(key); props.contains(c)) name = c;
      else
        for (auto& names : same)
          if (props.contains(names[0]) && std::ranges::find(names, key) != names.end()) {
            name = names[0];
            break;
          }
      if (name != key && (input.contains(name) || out.contains(name))) name = key;  // never overwrite a real value
    }
    // A list or object sent as a JSON string ("todos": "[{...}]"): decode it when the schema wants that type.
    if (value.is_string() && props.contains(name) && props[name].is_object()) {
      std::string want = props[name].value("type", "");
      if (want == "array" || want == "object") {
        Json parsed = Json::parse(value.get<std::string>(), nullptr, false);
        if (!parsed.is_discarded() && (want == "array" ? parsed.is_array() : parsed.is_object())) {
          out[name] = parsed;
          continue;
        }
      }
    }
    out[name] = value;
  }
  return out;
}

Json path_schema(Json schema) {
  auto props = schema.find("properties");
  if (props == schema.end() || !props->contains("filePath") || props->contains("path")) return schema;
  (*props)["path"] = (*props)["filePath"];
  props->erase("filePath");
  if (schema.contains("required"))
    for (auto& r : schema["required"])
      if (r == "filePath") r = "path";
  return schema;
}

std::string missing_params(const Json& schema, const Json& input) {
  std::string missing, sent;
  for (auto& r : schema.value("required", Json::array()))
    if (!input.contains(r.get<std::string>())) missing += (missing.empty() ? "" : ", ") + r.get<std::string>();
  if (missing.empty()) return "";
  for (auto& [key, _] : input.items()) sent += (sent.empty() ? "" : ", ") + key;
  return "missing required parameter: " + missing + " (you sent: " + (sent.empty() ? "nothing" : sent) + ")";
}

void Registry::add(std::unique_ptr<Tool> tool) {
  auto name = tool->name();
  tools_[name] = std::move(tool);
}

Tool* Registry::find(const std::string& name) const {
  auto it = tools_.find(name);
  return it == tools_.end() ? nullptr : it->second.get();
}

std::vector<Tool*> Registry::all() const {
  std::vector<Tool*> out;
  for (auto& [_, t] : tools_) out.push_back(t.get());
  return out;
}

std::string truncate(std::string text, size_t max_lines, size_t max_bytes) {
  bool cut = false;
  if (text.size() > max_bytes) {
    text.resize(max_bytes);
    cut = true;
  }
  size_t lines = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\n' && ++lines >= max_lines) {
      text.resize(i);
      cut = true;
      break;
    }
  }
  if (cut) text += "\n\n[output truncated; narrow the query or use offset/limit]";
  return text;
}

}  // namespace shaman::tool
