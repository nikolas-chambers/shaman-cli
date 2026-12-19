#pragma once

#include <iostream>
#include <optional>
#include <string>
#include <string_view>

// `shaman upgrade [version]`: replace the running binary with a release from
// GitHub (nikolas-chambers/shaman-cli, or $SHAMAN_UPDATE_REPO). Assets are
// named shaman-<os>-<arch>[.exe], as produced by .github/workflows/build.yml.
// Downloads are verified against the release asset digest or SHA256SUMS
// before replacement (set SHAMAN_ALLOW_UNVERIFIED_UPDATE=1 to bypass).
namespace shaman::update {

std::string asset_name();  // for this platform
std::string sha256_hex(std::string_view data);
std::string checksum_for_asset(std::string_view sums, std::string_view asset);  // "" if absent
// Messages go to `out`, errors to `err` (the terminal UI captures both).
int upgrade(const std::string& version, bool check_only, std::ostream& out = std::cout, std::ostream& err = std::cerr);
// "Skip this version": newer_version() stays quiet until a later release.
void skip_version(const std::string& tag);

// The latest release tag when it is newer than this build. Checks GitHub at most once a day (cached under the
// cache dir, 15 s timeout) and never when "update_check" is false or SHAMAN_NO_UPDATE_CHECK is set. Blocking:
// call it from a background thread. A skipped version is not reported.
std::optional<std::string> newer_version(bool enabled = true);

}  // namespace shaman::update
