#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
#include <vector>

// String helpers not covered by the STL. starts_with / ends_with / contains
// already exist on std::string(_view) (C++20/23); use those directly.
namespace PhString {

inline constexpr std::string_view kWhitespace = " \t\r\n\f\v";

// Trim returns a view into the input; copy with std::string(...) if it must
// outlive the source.
PH_API std::string_view trim(std::string_view s,
                             std::string_view chars = kWhitespace);
PH_API std::string_view ltrim(std::string_view s,
                              std::string_view chars = kWhitespace);
PH_API std::string_view rtrim(std::string_view s,
                              std::string_view chars = kWhitespace);

// Of ASCII alone: the letters and digits an identifier, a key or a URL is made
// of. ⚠️Not std::isalnum and its kin for text that may be UTF-8: they answer for
// the process's locale, and on macOS a byte of a Japanese character is a letter
// to them, with another case.
constexpr bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }
constexpr bool isAsciiLower(char c) { return c >= 'a' && c <= 'z'; }
constexpr bool isAsciiUpper(char c) { return c >= 'A' && c <= 'Z'; }
constexpr bool isAsciiAlpha(char c) {
  return isAsciiLower(c) || isAsciiUpper(c);
}
constexpr bool isAsciiAlnum(char c) {
  return isAsciiAlpha(c) || isAsciiDigit(c);
}
constexpr bool isAsciiSpace(char c) {
  return kWhitespace.find(c) != std::string_view::npos;
}
constexpr char toAsciiLower(char c) {
  return isAsciiUpper(c) ? static_cast<char>(c + ('a' - 'A')) : c;
}
constexpr char toAsciiUpper(char c) {
  return isAsciiLower(c) ? static_cast<char>(c - ('a' - 'A')) : c;
}

// The rest of the text as it is.
PH_API std::string toLower(std::string_view s);
PH_API std::string toUpper(std::string_view s);
PH_API bool equalsIgnoreCase(std::string_view a, std::string_view b);

PH_API std::vector<std::string_view> split(std::string_view s, char delim,
                                           bool keepEmpty = false);

// The number `s` begins with, read the way std::from_chars reads one: no
// whitespace or plus sign in front, a dot for the point whatever the locale.
// Returns how many characters the number took and leaves `value` alone when
// it took none -- no number there, or one a double cannot hold.
// Here rather than std::from_chars at each place that reads one: macOS lacks
// that for floating point (reflection/PhNumberText.hpp).
PH_API size_t parseDouble(std::string_view s, double &value);

} // namespace PhString
