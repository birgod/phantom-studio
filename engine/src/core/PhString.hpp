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

PH_API std::string toLower(std::string_view s);
PH_API std::string toUpper(std::string_view s);
PH_API bool equalsIgnoreCase(std::string_view a, std::string_view b);

PH_API std::vector<std::string_view> split(std::string_view s, char delim,
                                           bool keepEmpty = false);

// The number `s` begins with, read the way std::from_chars reads one: no
// whitespace or plus sign in front, a dot for the point whatever the locale.
// Returns how many characters the number took and leaves `value` alone when
// it took none -- no number there, or one a double cannot hold.
//
// Here rather than std::from_chars at each place that reads one, because
// macOS has that for floating point only from version 26 on.
PH_API size_t parseDouble(std::string_view s, double &value);

} // namespace PhString
