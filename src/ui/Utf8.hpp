#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fonetro::utf8 {

// UTF-8 helpers shared by the library search and UI tests. All functions are
// tolerant of malformed input (invalid bytes become U+FFFD).
std::vector<uint32_t> decode(std::string_view text);
std::string encode(const std::vector<uint32_t> &codepoints);
std::string encode(uint32_t codepoint);
std::string from_codepoints(std::string_view text, size_t count);
size_t count(std::string_view text);
// Lowercases ASCII A-Z only; multi-byte sequences are preserved untouched.
std::string lower_ascii(std::string text);
// Replaces every non-ASCII code point with '?'. Used only for fontless fallback
// and compact extension badges.
std::string ascii_fold(std::string_view text);

} // namespace fonetro::utf8
