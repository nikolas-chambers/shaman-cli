#include "shaman/cli/args.hpp"
#include "shaman/config/config.hpp"
#include "shaman/core/paths.hpp"
#include "shaman/core/strings.hpp"
#include "test.hpp"

using namespace shaman;

TEST(wildcard) {
  CHECK(str::wildcard("git status*", "git status --short"));
  CHECK(str::wildcard("*", ""));
  CHECK(!str::wildcard("git log*", "git push"));
  CHECK(str::wildcard("a?c", "abc"));
  CHECK(str::wildcard("*", "**/*.cpp"));  // literal stars in the subject
}

TEST(glob) {
  CHECK(str::glob("**/*.cpp", "src/a/b.cpp"));
  CHECK(str::glob("*.cpp", "src/a/b.cpp"));  // basename match anywhere
  CHECK(str::glob("src/*.hpp", "src/x.hpp"));
  CHECK(!str::glob("src/*.hpp", "src/a/x.hpp"));
  CHECK(str::glob("*.{c,h}pp", "x/y.hpp"));
  CHECK(!str::glob("*.cpp", "main.c"));
}

TEST(within) {
  CHECK(paths::within("/p", "/p/a/b"));
  CHECK(!paths::within("/p", "/p/../etc/passwd"));
  CHECK(!paths::within("/p", "/other"));
}

TEST(jsonc) {
  auto j = parse_jsonc(R"({
    // comment
    "model": "opencode/big-pickle", /* block */
    "list": [1, 2,],
  })");
  CHECK(j.has_value());
  CHECK_EQ((*j)["model"].get<std::string>(), std::string("opencode/big-pickle"));
  CHECK_EQ((*j)["list"].size(), size_t(2));
  auto s = parse_jsonc(R"({"url": "http://x,}"})");  // commas inside strings survive
  CHECK(s.has_value() && (*s)["url"] == "http://x,}");
}

TEST(config_substitution) {
#ifdef _WIN32
  _putenv_s("SHAMAN_TEST_VAR", "hello");
#else
  setenv("SHAMAN_TEST_VAR", "hello", 1);
#endif
  Json j = {{"a", "{env:SHAMAN_TEST_VAR} world"}, {"nested", {{"b", "{env:SHAMAN_TEST_UNSET}"}}}};
  substitute(j, "/");
  CHECK_EQ(j["a"].get<std::string>(), std::string("hello world"));
  CHECK_EQ(j["nested"]["b"].get<std::string>(), std::string(""));
}

TEST(parse_int_checked) {
  CHECK(str::parse_int(" 42 ") == std::optional<int64_t>(42));
  CHECK(str::parse_int("-7") == std::optional<int64_t>(-7));
  CHECK(!str::parse_int("12x"));
  CHECK(!str::parse_int("99999999999999999999999"));
  CHECK(!str::parse_int(""));
  CHECK(str::parse_uint("0") == std::optional<uint64_t>(0));
  CHECK(!str::parse_uint("-1"));
  CHECK(!str::parse_uint("18446744073709551616"));
}

TEST(memory_provider_config) {
  auto cfg = Config::from_json({{"memoryProviders", Json::array({Json{{"server", "meko"},
                                                                      {"datapackId", "dp-test"},
                                                                      {"agentId", "shaman"},
                                                                      {"tokenBudget", 1234},
                                                                      {"capture", false}}})}});
  CHECK(cfg.has_value());
  CHECK_EQ(cfg->memory_providers.size(), size_t(1));
  CHECK_EQ(cfg->memory_providers[0].server, std::string("meko"));
  CHECK_EQ(cfg->memory_providers[0].datapack_id, std::string("dp-test"));
  CHECK_EQ(cfg->memory_providers[0].token_budget, 1234);
  CHECK(!cfg->memory_providers[0].capture);
  CHECK_EQ(cfg->memory_providers[0].search_tool, std::string("context_search"));
}

TEST(args) {
  const char* argv[] = {"shaman", "run", "-m", "opencode/x", "--debug=http", "--yolo", "fix", "it"};
  auto a = cli::parse_args(8, const_cast<char**>(argv), {"yolo", "debug"}, {{"m", "model"}});
  CHECK_EQ(a.positional.size(), size_t(3));
  CHECK_EQ(*a.get("model"), std::string("opencode/x"));
  CHECK_EQ(*a.get("debug"), std::string("http"));
  CHECK(a.has("yolo"));
}
