#include "os/PhFileSequence.hpp"

#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace {

struct Name {
  std::string_view before; // the number
  std::string_view digits;
};

// More digits than a number of files has are a date, or a name.
constexpr size_t kMostDigits = 9;

std::optional<Name> nameOf(std::string_view stem) {
  size_t first = stem.size();
  while (first > 0 && PhString::isAsciiDigit(stem[first - 1]))
    --first;
  const size_t count = stem.size() - first;
  if (count == 0 || count > kMostDigits)
    return std::nullopt;
  return Name{stem.substr(0, first), stem.substr(first)};
}

uint64_t numberOf(std::string_view digits) {
  uint64_t number = 0;
  for (const char digit : digits)
    number = number * 10 + static_cast<uint64_t>(digit - '0');
  return number;
}

} // namespace

PhFileSequence PhFileSequence::of(const std::string &path) {
  PhFileSequence found;
  const fs::path file = PhFilePath::resolve(path);
  std::error_code error;
  if (!fs::is_regular_file(file, error))
    return found;
  found.files = {PhFilePath::toUtf8(file)};
  const std::string stem = PhFilePath::toUtf8(file.stem());
  const auto own = nameOf(stem);
  if (!own)
    return found;
  // Written with zeros in front, all are as long as each other; without, none
  // begins with one.
  const auto isLike = [&](std::string_view digits) {
    return digits.size() == own->digits.size() ||
           (digits.front() != '0' && own->digits.front() != '0');
  };
  std::vector<std::pair<uint64_t, std::string>> numbered;
  const fs::path folder = file.has_parent_path() ? file.parent_path() : ".";
  for (auto it = fs::directory_iterator(folder, error);
       !error && it != fs::directory_iterator(); it.increment(error)) {
    const fs::path &other = it->path();
    std::error_code failed;
    if (other.extension() != file.extension() || !it->is_regular_file(failed))
      continue;
    const std::string otherStem = PhFilePath::toUtf8(other.stem());
    const auto name = nameOf(otherStem);
    if (name && name->before == own->before && isLike(name->digits))
      numbered.emplace_back(numberOf(name->digits), PhFilePath::toUtf8(other));
  }
  if (numbered.size() < 2 || (own->digits.size() < 3 && numbered.size() < Many))
    return found;
  std::ranges::sort(numbered);
  found.files.clear();
  for (auto &[number, name] : numbered)
    found.files.push_back(std::move(name));
  return found;
}
