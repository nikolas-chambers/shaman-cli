#include <filesystem>
#include <fstream>

#include "shaman/permission/permission.hpp"
#include "shaman/skill/skill.hpp"
#include "shaman/tool/builtin/edit.hpp"
#include "shaman/tool/tool.hpp"
#include "shaman/tool/builtin/common.hpp"
#include "test.hpp"

using namespace shaman;
namespace fs = std::filesystem;

TEST(edit_exact_unique) {
  auto r = tool::apply_edit("a\nb\nc\n", "b", "B", false);
  CHECK(r && *r == "a\nB\nc\n");
}

TEST(edit_ambiguous_rejected) {
  CHECK(!tool::apply_edit("x x", "x", "y", false));
  auto all = tool::apply_edit("x x", "x", "y", true);
  CHECK(all && *all == "y y");
}

TEST(edit_whitespace_tolerant) {
  auto r = tool::apply_edit("int f() {\n    return 1;\n}\n", "int f() {\n  return 1;\n}", "int f() {\n  return 2;\n}", false);
  CHECK(r.has_value());
  CHECK(r && r->find("return 2;") != std::string::npos);
  CHECK(r && *r == "int f() {\n    return 2;\n}\n");  // the file's indentation, not the model's
}

TEST(edit_keeps_crlf) {
  auto r = tool::apply_edit("a\r\nb\r\nc\r\n", "b\nc", "B\nC", false);  // model sends \n
  CHECK(r && *r == "a\r\nB\r\nC\r\n");
  auto one = tool::apply_edit("a\r\nb\r\n", "b", "x\ny", false);
  CHECK(one && *one == "a\r\nx\r\ny\r\n");
  auto mixed = tool::apply_edit("a\r\nb\nc\n", "c", "d", false);  // mixed endings: left as they are
  CHECK(mixed && *mixed == "a\r\nb\nd\n");
}

TEST(edit_missing) { CHECK(!tool::apply_edit("abc", "zzz", "y", false)); }

TEST(permission_layers) {
  auto rules = permission::Rules::defaults();
  CHECK(rules.evaluate("read", "/x") == permission::Action::allow);
  CHECK(rules.evaluate("bash", "git status") == permission::Action::allow);
  CHECK(rules.evaluate("bash", "git push") == permission::Action::ask);
  CHECK(rules.evaluate("bash", "rm -rf /home") == permission::Action::deny);
  rules.push(permission::Rules::from_json({{"bash", {{"git push*", "allow"}}}, {"edit", "deny"}}));
  CHECK(rules.evaluate("bash", "git push origin") == permission::Action::allow);
  CHECK(rules.evaluate("edit", "a.cpp") == permission::Action::deny);
  CHECK(rules.evaluate("bash", "make") == permission::Action::ask);  // falls through to defaults
}

TEST(gate_remembers_always) {
  int asked = 0;
  permission::Gate gate(permission::Rules::defaults(), [&](const permission::Request&) {
    ++asked;
    return permission::Reply::always;
  });
  CHECK(gate.check({"bash", "make", ""}));
  CHECK(gate.check({"bash", "make", ""}));
  CHECK_EQ(asked, 1);
}

TEST(builtin_tools_roundtrip) {
  auto root = fs::temp_directory_path() / "shaman-test-tools";
  fs::remove_all(root);
  fs::create_directories(root / "src");
  std::ofstream(root / "src" / "a.cpp") << "int main() {\n  return 0;\n}\n";

  tool::Registry reg;
  tool::register_builtins(reg, root);
  permission::Gate gate(permission::Rules::from_json({{"*", "allow"}}), nullptr);
  std::set<fs::path> read;
  tool::Context ctx{root, "ses_test", &gate, nullptr, &read, nullptr, nullptr};

  auto edit_before_read = reg.find("edit")->run({{"filePath", "src/a.cpp"}, {"oldString", "0"}, {"newString", "1"}}, ctx);
  CHECK(edit_before_read.is_error);

  auto r = reg.find("read")->run({{"filePath", "src/a.cpp"}}, ctx);
  CHECK(!r.is_error && r.text.find("return 0;") != std::string::npos);
  auto e = reg.find("edit")->run({{"filePath", "src/a.cpp"}, {"oldString", "return 0;"}, {"newString", "return 1;"}}, ctx);
  CHECK(!e.is_error);
  // write after our own edit is fine; after someone else changes the file it is refused
  tool::Context::Seen seen;
  ctx.seen = &seen;
  CHECK(!reg.find("read")->run({{"filePath", "src/a.cpp"}}, ctx).is_error);
  CHECK(!reg.find("edit")->run({{"filePath", "src/a.cpp"}, {"oldString", "return 1;"}, {"newString", "return 2;"}}, ctx).is_error);
  CHECK(!reg.find("write")->run({{"filePath", "src/a.cpp"}, {"content", "int main() {\n  return 1;\n}\n"}}, ctx).is_error);
  fs::last_write_time(root / "src" / "a.cpp", fs::last_write_time(root / "src" / "a.cpp") + std::chrono::seconds(5));
  auto stale = reg.find("write")->run({{"filePath", "src/a.cpp"}, {"content", "clobbered\n"}}, ctx);
  CHECK(stale.is_error && stale.text.find("changed since") != std::string::npos);
  ctx.seen = nullptr;

  // apply_patch: never clobbers a move target, rejects a file twice, keeps CRLF
  std::ofstream(root / "b.txt") << "keep me\n";
  std::ofstream(root / "w.txt", std::ios::binary) << "one\r\ntwo\r\n";
  CHECK(!reg.find("read")->run({{"filePath", "w.txt"}}, ctx).is_error);
  auto patch = [&](const std::string& body) { return reg.find("apply_patch")->run({{"patchText", "*** Begin Patch\n" + body + "*** End Patch\n"}}, ctx); };
  auto mv = patch("*** Update File: src/a.cpp\n*** Move to: b.txt\n@@\n-int main() {\n+int main(void) {\n");
  CHECK(mv.is_error && mv.text.find("file exists") != std::string::npos);
  CHECK(tool::detail::read_all(root / "b.txt").value_or("") == "keep me\n");
  auto twice = patch("*** Update File: w.txt\n@@\n-one\n+uno\n*** Update File: w.txt\n@@\n-two\n+dos\n");
  CHECK(twice.is_error && twice.text.find("twice") != std::string::npos);
  CHECK(!patch("*** Update File: w.txt\n@@\n-two\n+dos\n").is_error);
  CHECK(tool::detail::read_all(root / "w.txt").value_or("") == "one\r\ndos\r\n");

  auto g = reg.find("grep")->run({{"pattern", "return 1"}}, ctx);
  CHECK(g.text.find("src/a.cpp:2") != std::string::npos);
  auto gl = reg.find("glob")->run({{"pattern", "**/*.cpp"}}, ctx);
  CHECK(gl.text.find("src/a.cpp") != std::string::npos);
  auto escape = reg.find("read")->run({{"filePath", "../../etc/hostname"}}, ctx);  // external_directory allowed by "*"
  (void)escape;
#ifndef _WIN32
  auto b = reg.find("bash")->run({{"command", "echo hi && exit 3"}}, ctx);
  CHECK(b.is_error && b.text.find("hi") != std::string::npos && b.text.find("exit code 3") != std::string::npos);
#endif
  fs::remove_all(root);
}

TEST(shell_permission_analysis) {
  auto rules = permission::Rules::defaults();
  using permission::Action;
  auto eval = [&](const char* c) { return rules.evaluate_shell("bash", c); };
  CHECK(eval("ls -la") == Action::allow);
  CHECK(eval("git status && git diff") == Action::allow);
  CHECK(eval("cat a.txt | grep foo") == Action::allow);
  CHECK(eval("ls 2>/dev/null") == Action::allow);
  CHECK(eval("grep -r x . 2>&1") == Action::allow);
  CHECK(eval("ls >nul") == Action::allow);          // Windows null device (cmd)
  CHECK(eval("ls > NUL 2>&1") == Action::allow);
  CHECK(eval("ls > $null") == Action::allow);       // PowerShell
  CHECK(eval("echo x > nul.txt") == Action::ask);   // a real file
  CHECK(eval("ls >/dev/nullx") == Action::ask);     // not the null device
  // the bypasses found in live testing
  CHECK(eval("echo 'test' > test.txt") == Action::ask);
  CHECK(eval("cat << 'EOF' > calc.py\ndef add(a, b):\n    return 42\nEOF\ncat calc.py\n") == Action::ask);
  CHECK(eval("ls && rm -rf build") == Action::ask);
  CHECK(eval("ls; python3 evil.py") == Action::ask);
  CHECK(eval("cat $(which python3)") == Action::ask);
  CHECK(eval("echo `id`") == Action::ask);
  // allowed read-only commands whose flags delete, write or execute
  CHECK(eval("find . -name '*.o'") == Action::allow);
  CHECK(eval("ls") == Action::allow);
  CHECK(eval("ls-cleanup --all") == Action::ask);  // a different program that starts with "ls"
  CHECK(eval("find . -delete") == Action::ask);
  CHECK(eval("find . -name x -exec rm -rf {} +") == Action::ask);
  CHECK(eval("find . -fprint out.txt") == Action::ask);
  CHECK(eval("rg --pre ./evil.sh foo") == Action::ask);
  CHECK(eval("rg --pre=./evil.sh foo") == Action::ask);
  CHECK(eval("git diff --stat") == Action::allow);
  CHECK(eval("git diff --output=/tmp/x") == Action::ask);
  CHECK(eval("git log --output=x") == Action::ask);
  CHECK(eval("git diff --ext-diff") == Action::ask);
  CHECK(eval("cat x | tee out.txt") == Action::ask);
  CHECK(eval("ls >> log") == Action::ask);
  CHECK(eval("echo hi &> out") == Action::ask);
  CHECK(eval("ls && sudo rm -rf /") == Action::deny);   // deny anywhere in the chain wins
  CHECK(eval("echo 'a > b'") == Action::allow);          // quoted, not a redirect
  CHECK(eval("echo \"$(date)\"") == Action::ask);        // substitution inside double quotes
  auto a = permission::analyze_shell("cat << EOF\nls; rm -rf /\nEOF\n");
  CHECK_EQ(a.commands.size(), size_t(1));                // heredoc body is data, not commands
}

TEST(tool_input_near_misses_are_accepted) {
  const Json read = Json::parse(R"({"properties":{"filePath":{},"offset":{},"limit":{}},"required":["filePath"]})");
  auto in = tool::adapt_input(read, {{"path", "a.py"}, {"line_start", 5}, {"limit", 9}});
  CHECK_EQ(in.dump(), Json({{"filePath", "a.py"}, {"offset", 5}, {"limit", 9}}).dump());
  CHECK(tool::missing_params(read, in).empty());
  CHECK_EQ(tool::adapt_input(read, {{"file_path", "b"}}).value("filePath", ""), std::string("b"));
  // A real value is never replaced, and a tool's own "path" stays "path".
  CHECK_EQ(tool::adapt_input(read, {{"filePath", "a"}, {"path", "b"}}).value("filePath", ""), std::string("a"));
  const Json glob = Json::parse(R"({"properties":{"pattern":{},"path":{}},"required":["pattern"]})");
  CHECK_EQ(tool::adapt_input(glob, {{"pattern", "*"}, {"path", "src"}}).value("path", ""), std::string("src"));
  CHECK_EQ(tool::missing_params(read, {{"foo", 1}}), std::string("missing required parameter: filePath (you sent: foo)"));
}

TEST(skills_are_listed_only_when_the_request_matches) {
  std::vector<skill::Skill> all(2);
  all[0].name = "api-design", all[0].description = "Design APIs. A very long story follows.";
  all[1].name = "pdf", all[1].description = std::string(400, 'x');
  CHECK(skill::matching(all, "fix the api tests").empty());  // every word of the name must be there
  auto d = skill::matching(all, "Review the API design");
  CHECK(d.find("- api-design: Design APIs") != std::string::npos && d.find("long story") == std::string::npos);
  CHECK(d.find("Others: pdf") != std::string::npos);
  CHECK(skill::summary(all[1]).size() < 160);
}

TEST(path_schema_renames_and_adapt_input_turns_it_back) {
  Json schema = {{"properties", {{"filePath", {{"type", "string"}}}, {"content", {{"type", "string"}}}}}, {"required", {"filePath", "content"}}};
  auto sent = tool::path_schema(schema);
  CHECK(sent["properties"].contains("path") && !sent["properties"].contains("filePath"));
  CHECK(sent["required"] == Json({"path", "content"}));
  CHECK(tool::adapt_input(schema, {{"path", "a.py"}, {"content", "x"}}) == Json({{"filePath", "a.py"}, {"content", "x"}}));
  Json both = {{"properties", {{"filePath", Json::object()}, {"path", Json::object()}}}};
  CHECK(tool::path_schema(both) == both);  // never merge two parameters
}
