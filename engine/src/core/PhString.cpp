#include "core/PhString.hpp"

#include <cctype>
#if defined(__APPLE__)
#include <cerrno>
#include <cmath>
#include <cstdlib>

#include <xlocale.h>
#else
#include <charconv>
#endif

namespace PhString {

std::string_view ltrim(std::string_view s, std::string_view chars) {
  const auto pos = s.find_first_not_of(chars);
  return pos == std::string_view::npos ? std::string_view{} : s.substr(pos);
}

std::string_view rtrim(std::string_view s, std::string_view chars) {
  const auto pos = s.find_last_not_of(chars);
  return pos == std::string_view::npos ? std::string_view{}
                                       : s.substr(0, pos + 1);
}

std::string_view trim(std::string_view s, std::string_view chars) {
  return rtrim(ltrim(s, chars), chars);
}

std::string toLower(std::string_view s) {
  std::string out(s);
  for (char &c : out)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string toUpper(std::string_view s) {
  std::string out(s);
  for (char &c : out)
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i])))
      return false;
  return true;
}

std::vector<std::string_view> split(std::string_view s, char delim,
                                    bool keepEmpty) {
  std::vector<std::string_view> out;
  size_t start = 0;
  while (true) {
    const size_t pos = s.find(delim, start);
    const std::string_view piece =
        s.substr(start, pos == std::string_view::npos ? pos : pos - start);
    if (keepEmpty || !piece.empty())
      out.push_back(piece);
    if (pos == std::string_view::npos)
      break;
    start = pos + 1;
  }
  return out;
}

size_t parseDouble(std::string_view s, double &value) {
#if defined(__APPLE__)
  // ⚠️ The C++ library on macOS reads floating point with from_chars only
  // from macOS 26 on, and the application runs on older. strtod reads the
  // same numbers once it is kept from what from_chars does not take:
  // whitespace or a plus sign in front, and hexadecimal, of which from_chars
  // reads the zero and stops.
  if (s.empty() || s.front() == '+' ||
      std::isspace(static_cast<unsigned char>(s.front())))
    return 0;
  const size_t digits = s.front() == '-' ? 1 : 0;
  if (s.size() > digits + 1 && s[digits] == '0' &&
      (s[digits + 1] == 'x' || s[digits + 1] == 'X')) {
    value = digits ? -0.0 : 0.0;
    return digits + 1;
  }
  // strtod wants an end it can find for itself.
  const std::string text(s);
  char *end = nullptr;
  errno = 0;
  // In the C locale, which is what no locale means here: the user's may
  // well have a comma for the point.
  const double parsed = strtod_l(text.c_str(), &end, nullptr);
  if (end == text.c_str())
    return 0;
  // Too large or too small to hold, which from_chars calls an error.
  if (errno == ERANGE && (std::isinf(parsed) || parsed == 0.0))
    return 0;
  value = parsed;
  return static_cast<size_t>(end - text.c_str());
#else
  double parsed = 0.0;
  const auto [last, error] =
      std::from_chars(s.data(), s.data() + s.size(), parsed);
  if (error != std::errc())
    return 0;
  value = parsed;
  return static_cast<size_t>(last - s.data());
#endif
}

} // namespace PhString
