#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

using PhUrlFields = std::vector<std::pair<std::string, std::string>>;

// Percent-encoded for a URL's query (RFC 3986: all but A-Z a-z 0-9 - . _ ~).
PH_API std::string phUrlEncode(std::string_view text);
// %XX back to bytes, and + to a space as a form has it. A % without two hex
// digits stays as it is.
PH_API std::string phUrlDecode(std::string_view text);
// "a=1&b=x%20y": a query, or an application/x-www-form-urlencoded body.
PH_API std::string phFormEncode(const PhUrlFields &fields);
PH_API PhUrlFields phFormDecode(std::string_view text);
