#pragma once

#include <string>
#include <vector>

// Terminal rendering helpers: Markdown to ANSI-styled lines, word wrapping
// that ignores escape codes, and display width for UTF-8.
namespace shaman::tui {

size_t display_width(std::string_view s);  // code points, ANSI escapes excluded
std::string clip(const std::string& styled, size_t width);  // cut to width, keeping escapes

// False when the terminal's locale isn't UTF-8; the UI then draws ASCII only.
bool unicode();
std::string glyph(const char* utf8, const char* ascii);
std::string rule(size_t n);  // a horizontal line of n cells (─, or - in ASCII mode)
std::vector<std::string> hard_wrap(const std::string& text, size_t width);  // plain text cut at exactly `width` cells
std::vector<std::string> wrap(const std::string& styled, size_t width, const std::string& indent = "");

// Render Markdown (headings, lists, quotes, fenced code, **bold**, *italic*,
// `code`) to styled lines wrapped at `width`.
std::vector<std::string> render_markdown(const std::string& text, size_t width);

}  // namespace shaman::tui
