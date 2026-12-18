#pragma once

// The version comes from project() in CMakeLists.txt, so a release bump is one edit.
#ifndef SHAMAN_VERSION
#error "SHAMAN_VERSION is set by CMakeLists.txt (target shaman_core)"
#endif

namespace shaman {
inline constexpr const char* kVersion = SHAMAN_VERSION;
}
