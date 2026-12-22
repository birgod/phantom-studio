#include "reflection/PhNumberText.hpp"

#include <charconv>
#include <string>
#if defined(__APPLE__)
#include <cerrno>
#include <cmath>
#include <cstdlib>

#include <xlocale.h>
#endif

namespace PhNumberText {

size_t parseReal(std::string_view text, double &value) {
#if defined(__APPLE__)
  // strtod reads the same numbers as from_chars once it is kept from what that
  // does not take: whitespace or a plus sign in front, and hexadecimal, of
  // which from_chars reads the zero and stops.
  if (text.empty() || text.front() == '+' ||
      std::string_view(" \t\n\v\f\r").find(text.front()) !=
          std::string_view::npos)
    return 0;
  const size_t digits = text.front() == '-' ? 1 : 0;
  if (text.size() > digits + 1 && text[digits] == '0' &&
      (text[digits + 1] == 'x' || text[digits + 1] == 'X')) {
    value = digits ? -0.0 : 0.0;
    return digits + 1;
  }
  // strtod wants an end it can find for itself.
  const std::string terminated(text);
  char *end = nullptr;
  errno = 0;
  // In the C locale, which is what no locale means here: the user's may well
  // have a comma for the point.
  const double parsed = strtod_l(terminated.c_str(), &end, nullptr);
  if (end == terminated.c_str())
    return 0;
  // Too large or too small to hold, which from_chars calls an error.
  if (errno == ERANGE && (std::isinf(parsed) || parsed == 0.0))
    return 0;
  value = parsed;
  return static_cast<size_t>(end - terminated.c_str());
#else
  double parsed = 0.0;
  const auto [last, error] =
      std::from_chars(text.data(), text.data() + text.size(), parsed);
  if (error != std::errc())
    return 0;
  value = parsed;
  return static_cast<size_t>(last - text.data());
#endif
}

} // namespace PhNumberText
