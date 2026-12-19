#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string_view>

namespace PhNumberText {

// The number `text` begins with, read the way std::from_chars reads one: no
// whitespace or plus sign in front, a dot for the point whatever the locale.
// Returns how many characters the number took and leaves `value` alone when it
// took none -- no number there, or one a double cannot hold.
//
// ⚠️ Not std::from_chars itself: macOS has that for floating point only from
// version 26 on, and the application runs on older.
PH_API size_t parseReal(std::string_view text, double &value);

} // namespace PhNumberText
