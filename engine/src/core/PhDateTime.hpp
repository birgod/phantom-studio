#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>

// A calendar date and wall-clock time (local time, second resolution). Used as
// a graph value type: carried through ports via PhVariant as a shared_ptr, the
// same way PhVector/PhColor are.
class PH_API PhDateTime {
public:
  constexpr PhDateTime() = default;
  constexpr PhDateTime(int year, int month, int day, int hour, int minute,
                       int second)
      : _year(year), _month(month), _day(day), _hour(hour), _minute(minute),
        _second(second) {}

  // Current local system time.
  static PhDateTime now();
  // Local time corresponding to a Unix timestamp (seconds since epoch).
  static PhDateTime fromUnixSeconds(int64_t seconds);
  // Parse a textual date/time. Reads up to six integers in
  // year-month-day-hour-minute-second order, ignoring any separators, so
  // "2026-06-19T12:30:00", "2026/06/19 12:30", and "2026-06-19" all work.
  // Missing trailing fields default to the start of the day.
  static PhDateTime fromString(const std::string &text);

  // Seconds since the Unix epoch for this local date/time.
  int64_t toUnixSeconds() const;
  // ISO-8601 "YYYY-MM-DDTHH:MM:SS".
  std::string toIso8601() const;

  int year() const { return _year; }
  int month() const { return _month; }
  int day() const { return _day; }
  int hour() const { return _hour; }
  int minute() const { return _minute; }
  int second() const { return _second; }

  void setYear(int year) { _year = year; }
  void setMonth(int month) { _month = month; }
  void setDay(int day) { _day = day; }
  void setHour(int hour) { _hour = hour; }
  void setMinute(int minute) { _minute = minute; }
  void setSecond(int second) { _second = second; }

  bool operator==(const PhDateTime &other) const;
  bool operator!=(const PhDateTime &other) const;

private:
  int _year{1970};
  int _month{1};
  int _day{1};
  int _hour{0};
  int _minute{0};
  int _second{0};
};
