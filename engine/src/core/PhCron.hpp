#pragma once

#include "reflection/PhApi.hpp"

#include <bitset>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// A schedule in cron's five fields -- minute hour day-of-month month
// day-of-week -- in local time: "0 9 * * 1-5" is 9:00 on weekdays. Lists
// (1,15), ranges (1-5), steps (*/10, 0-30/5), names (JAN, MON), 0 or 7 for
// Sunday, and @hourly @daily @weekly @monthly @yearly. As in cron, when both
// day fields are restricted a day matches if either does.
class PH_API PhCron {
public:
  // Nothing, with why in `error`, when it does not read.
  static std::optional<PhCron> parse(std::string_view text,
                                     std::string *error = nullptr);

  // The first minute after `unixSeconds` it names, in Unix seconds; -1 when
  // there is none within years (the 30th of February).
  int64_t next(int64_t unixSeconds) const;

private:
  std::bitset<60> _minutes;
  std::bitset<24> _hours;
  std::bitset<32> _days;    // 1..31
  std::bitset<13> _months;  // 1..12
  std::bitset<7> _weekdays; // 0 = Sunday
  bool _anyDay = true;
  bool _anyWeekday = true;

  bool dayMatches(int day, int weekday) const;
};
