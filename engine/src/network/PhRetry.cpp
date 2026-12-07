#include "network/PhRetry.hpp"

#include "network/PhMimeMessage.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

std::chrono::milliseconds phBackoff(std::chrono::milliseconds first,
                                    int attempt,
                                    std::chrono::milliseconds longest) {
  const double doubled = static_cast<double>(first.count()) *
                         std::pow(2.0, std::clamp(attempt - 1, 0, 62));
  const double cap = static_cast<double>(std::max(longest, first).count());
  return std::chrono::milliseconds(
      static_cast<int64_t>(std::min(doubled, cap)));
}

std::optional<std::chrono::milliseconds> phRetryAfter(std::string_view value) {
  while (!value.empty() &&
         std::isspace(static_cast<unsigned char>(value.front())))
    value.remove_prefix(1);
  while (!value.empty() &&
         std::isspace(static_cast<unsigned char>(value.back())))
    value.remove_suffix(1);
  if (value.empty())
    return std::nullopt;
  if (std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; })) {
    if (value.size() > 9)
      return std::chrono::hours(24 * 365);
    return std::chrono::seconds(std::stoll(std::string(value)));
  }
  // HTTP dates are the IMF-fixdate of mail headers.
  const int64_t at = phParseMailDate(value);
  if (at == 0)
    return std::nullopt;
  const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  return std::chrono::seconds(std::max<int64_t>(at - now, 0));
}
