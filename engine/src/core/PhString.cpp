#include "core/PhString.hpp"

#include "reflection/PhNumberText.hpp"

#include <cctype>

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
  return PhNumberText::parseReal(s, value);
}

} // namespace PhString
