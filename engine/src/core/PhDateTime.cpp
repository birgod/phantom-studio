#include "core/PhDateTime.hpp"

#include "reflection/PhReflection.hpp"

#include <cctype>
#include <charconv>
#include <chrono>
#include <ctime>
#include <format>

namespace {
// Local-time breakdown of a time_t, portably across platforms.
std::tm toLocalTm(std::time_t t) {
  std::tm out{};
#if defined(_WIN32)
  localtime_s(&out, &t);
#else
  localtime_r(&t, &out);
#endif
  return out;
}
} // namespace

PhDateTime PhDateTime::now() {
  const auto t =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  return fromUnixSeconds(static_cast<int64_t>(t));
}

PhDateTime PhDateTime::fromUnixSeconds(int64_t seconds) {
  const std::tm tm = toLocalTm(static_cast<std::time_t>(seconds));
  return PhDateTime(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                    tm.tm_min, tm.tm_sec);
}

PhDateTime PhDateTime::fromString(const std::string &text) {
  // year, month, day, hour, minute, second (start-of-day defaults).
  int parts[6] = {1970, 1, 1, 0, 0, 0};
  const char *p = text.data();
  const char *end = p + text.size();
  for (size_t idx = 0; idx < 6 && p < end;) {
    if (std::isdigit(static_cast<unsigned char>(*p))) {
      int value = 0;
      auto res = std::from_chars(p, end, value);
      if (res.ec == std::errc()) {
        parts[idx++] = value;
        p = res.ptr;
        continue;
      }
    }
    ++p;
  }
  return PhDateTime(parts[0], parts[1], parts[2], parts[3], parts[4], parts[5]);
}

int64_t PhDateTime::toUnixSeconds() const {
  std::tm tm{};
  tm.tm_year = _year - 1900;
  tm.tm_mon = _month - 1;
  tm.tm_mday = _day;
  tm.tm_hour = _hour;
  tm.tm_min = _minute;
  tm.tm_sec = _second;
  tm.tm_isdst = -1; // let the runtime resolve DST for this local time
  return static_cast<int64_t>(std::mktime(&tm));
}

std::string PhDateTime::toIso8601() const {
  return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}", _year, _month, _day,
                     _hour, _minute, _second);
}

bool PhDateTime::operator==(const PhDateTime &other) const {
  return _year == other._year && _month == other._month && _day == other._day &&
         _hour == other._hour && _minute == other._minute &&
         _second == other._second;
}

bool PhDateTime::operator!=(const PhDateTime &other) const {
  return !(*this == other);
}

PH_REGISTRATION {
  PhType<PhDateTime>("DateTime")
      .module("Core")
      .constructor<>()
      .constructor<int, int, int, int, int, int>()
      .property("year", &PhDateTime::year, &PhDateTime::setYear)
      .property("month", &PhDateTime::month, &PhDateTime::setMonth)
      .property("day", &PhDateTime::day, &PhDateTime::setDay)
      .property("hour", &PhDateTime::hour, &PhDateTime::setHour)
      .property("minute", &PhDateTime::minute, &PhDateTime::setMinute)
      .property("second", &PhDateTime::second, &PhDateTime::setSecond)
      .method("toUnixSeconds", &PhDateTime::toUnixSeconds)
      .method("toIso8601", &PhDateTime::toIso8601)
      .static_method("fromString", &PhDateTime::fromString)
      .static_method("now", &PhDateTime::now)
      .static_method("fromUnixSeconds", &PhDateTime::fromUnixSeconds);
}
