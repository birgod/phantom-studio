#pragma once

#include "PhApi.hpp"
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

} // namespace PhString
