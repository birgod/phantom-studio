#include "core/PhCron.hpp"

#include <array>
#include <cctype>
#include <charconv>
#include <ctime>
#include <format>
#include <vector>

namespace {

struct Field {
  const char *name;
  int low;
  int high;
  // Names for low, low + 1, ...; null when the field has none.
  const std::array<std::string_view, 12> *names = nullptr;
};

constexpr std::array<std::string_view, 12> kMonths = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
constexpr std::array<std::string_view, 12> kWeekdays = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};

std::vector<std::string_view> split(std::string_view text, char by) {
  std::vector<std::string_view> parts;
  size_t from = 0;
  for (size_t at = 0; at <= text.size(); ++at)
    if (at == text.size() || text[at] == by) {
      parts.push_back(text.substr(from, at - from));
      from = at + 1;
    }
  return parts;
}

std::optional<int> valueOf(std::string_view text, const Field &field) {
  if (field.names) {
    std::string upper;
    for (const char c : text)
      upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (size_t i = 0; i < field.names->size(); ++i)
      if (!(*field.names)[i].empty() && (*field.names)[i] == upper)
        return field.low + static_cast<int>(i);
  }
  int value = 0;
  const auto [end, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc() || end != text.data() + text.size())
    return std::nullopt;
  return value;
}

// Sets in `bits` what `text` names; why not when it does not read.
std::string readField(std::string_view text, const Field &field,
                      std::vector<bool> &bits) {
  // Sunday is 7 too.
  const int high = field.names == &kWeekdays ? 7 : field.high;
  for (const std::string_view item : split(text, ',')) {
    const auto slash = item.find('/');
    const std::string_view range = item.substr(0, slash);
    int step = 1;
    if (slash != std::string_view::npos) {
      const auto parsed = valueOf(item.substr(slash + 1), Field{});
      if (!parsed || *parsed <= 0)
        return std::format("the {} field has a step that is not a count: {}",
                           field.name, item);
      step = *parsed;
    }
    int from = field.low;
    int to = high;
    if (range != "*") {
      const auto dash = range.find('-');
      const auto first = valueOf(range.substr(0, dash), field);
      const auto last = dash == std::string_view::npos
                            ? first
                            : valueOf(range.substr(dash + 1), field);
      if (!first || !last)
        return std::format("the {} field does not read: {}", field.name, item);
      from = *first;
      // "5/15": from 5 on.
      to = dash == std::string_view::npos && slash != std::string_view::npos
               ? high
               : *last;
    }
    if (from < field.low || to > high || from > to)
      return std::format("the {} field goes past {}-{}: {}", field.name,
                         field.low, field.high, item);
    for (int value = from; value <= to; value += step)
      bits[field.names == &kWeekdays && value == 7 ? 0 : value] = true;
  }
  return {};
}

template <size_t N> std::bitset<N> bitsOf(const std::vector<bool> &bits) {
  std::bitset<N> out;
  for (size_t i = 0; i < N && i < bits.size(); ++i)
    out[i] = bits[i];
  return out;
}

std::tm localOf(std::time_t t) {
  std::tm out{};
#if defined(_WIN32)
  localtime_s(&out, &t);
#else
  localtime_r(&t, &out);
#endif
  return out;
}

} // namespace

std::optional<PhCron> PhCron::parse(std::string_view text, std::string *error) {
  const auto fail = [&](std::string why) -> std::optional<PhCron> {
    if (error)
      *error = std::move(why);
    return std::nullopt;
  };
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.front())))
    text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.remove_suffix(1);
  if (text == "@hourly")
    text = "0 * * * *";
  else if (text == "@daily" || text == "@midnight")
    text = "0 0 * * *";
  else if (text == "@weekly")
    text = "0 0 * * 0";
  else if (text == "@monthly")
    text = "0 0 1 * *";
  else if (text == "@yearly" || text == "@annually")
    text = "0 0 1 1 *";

  std::vector<std::string_view> fields;
  for (const std::string_view part : split(text, ' '))
    if (!part.empty())
      fields.push_back(part);
  if (fields.size() != 5)
    return fail(std::format("cron has five fields (minute hour day month "
                            "weekday), not {}: \"{}\"",
                            fields.size(), text));

  static const Field kFields[5] = {{"minute", 0, 59},
                                   {"hour", 0, 23},
                                   {"day", 1, 31},
                                   {"month", 1, 12, &kMonths},
                                   {"weekday", 0, 6, &kWeekdays}};
  PhCron cron;
  std::vector<bool> bits[5];
  for (int i = 0; i < 5; ++i) {
    bits[i].assign(64, false);
    if (std::string why = readField(fields[i], kFields[i], bits[i]);
        !why.empty())
      return fail(std::move(why));
  }
  cron._minutes = bitsOf<60>(bits[0]);
  cron._hours = bitsOf<24>(bits[1]);
  cron._days = bitsOf<32>(bits[2]);
  cron._months = bitsOf<13>(bits[3]);
  cron._weekdays = bitsOf<7>(bits[4]);
  // As cron has it: a field that begins with * leaves the day to the other.
  cron._anyDay = fields[2].front() == '*';
  cron._anyWeekday = fields[4].front() == '*';
  return cron;
}

bool PhCron::dayMatches(int day, int weekday) const {
  if (_anyDay || _anyWeekday)
    return _days[day] && _weekdays[weekday];
  return _days[day] || _weekdays[weekday];
}

int64_t PhCron::next(int64_t unixSeconds) const {
  std::tm tm = localOf(static_cast<std::time_t>(unixSeconds));
  tm.tm_sec = 0;
  ++tm.tm_min;
  tm.tm_isdst = -1;
  std::time_t at = std::mktime(&tm);
  // Skipping a month, a day or an hour at a time: a few thousand steps cover
  // years.
  for (int step = 0; step < 100000; ++step) {
    tm = localOf(at);
    tm.tm_isdst = -1;
    if (!_months[tm.tm_mon + 1]) {
      tm.tm_mon += 1;
      tm.tm_mday = 1;
      tm.tm_hour = 0;
      tm.tm_min = 0;
    } else if (!dayMatches(tm.tm_mday, tm.tm_wday)) {
      tm.tm_mday += 1;
      tm.tm_hour = 0;
      tm.tm_min = 0;
    } else if (!_hours[tm.tm_hour]) {
      tm.tm_hour += 1;
      tm.tm_min = 0;
    } else if (!_minutes[tm.tm_min]) {
      tm.tm_min += 1;
    } else {
      return static_cast<int64_t>(at);
    }
    const std::time_t later = std::mktime(&tm);
    // A clock set back an hour (the end of summer time) must not hold it.
    at = later > at ? later : at + 60;
  }
  return -1;
}
