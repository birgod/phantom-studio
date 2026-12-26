#include "font/PhTextNumber.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {

// Of these a double knows each.
constexpr size_t kMostDigits = 15;
constexpr uint64_t kMostSteps = 1'000'000'000'000'000;

constexpr char32_t kWideZero = U'０';

bool isOneOf(std::u32string_view these, char32_t c) {
  return these.find(c) != std::u32string_view::npos;
}
bool isDigit(char32_t c, char32_t zero) { return c >= zero && c < zero + 10; }
bool isDigit(char32_t c) { return isDigit(c, U'0') || isDigit(c, kWideZero); }
bool isMinus(char32_t c) { return isOneOf(U"-\u2212－", c); }
bool isSign(char32_t c) { return isMinus(c) || c == U'+' || c == U'＋'; }
bool isPoint(char32_t c) { return c == U'.' || c == U'．'; }
// Not the space, which is between two numbers as well.
bool isSeparator(char32_t c) {
  return isPoint(c) || isOneOf(U",，'’\u00A0\u2009\u202F", c);
}
bool isLatin(char32_t c) {
  return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') ||
         (c >= 0xC0 && c <= 0x24F) || (c >= U'Ａ' && c <= U'Ｚ') ||
         (c >= U'ａ' && c <= U'ｚ');
}

uint64_t unitOf(char32_t c) {
  switch (c) {
  case U'兆':
    return 1'000'000'000'000;
  case U'億':
  case U'亿':
    return 100'000'000;
  case U'万':
  case U'萬':
    return 10'000;
  default:
    return 0;
  }
}

// Digits with what is between them.
struct Digits {
  size_t end = 0;
  size_t count = 0; // of digits before the point
  size_t decimals = 0;
  uint64_t whole = 0; // with the decimals, as if there were no point
  bool hasZerosFirst = false;
  char32_t separator = 0, point = 0;
  bool isKnown() const { return count + decimals <= kMostDigits; }
};

Digits digitsAt(std::u32string_view text, size_t from) {
  const char32_t zero = isDigit(text[from], U'0') ? U'0' : kWideZero;
  const auto at = [&](size_t i) { return i < text.size() ? text[i] : 0; };
  const auto endOf = [&](size_t i) {
    while (isDigit(at(i), zero))
      ++i;
    return i;
  };

  Digits found;
  size_t end = endOf(from);
  const size_t first = end - from;
  // Thousands: three digits after each.
  if (const char32_t c = at(end);
      first <= 3 && text[from] != zero && isSeparator(c)) {
    size_t groups = 0, last = end;
    while (at(last) == c && endOf(last + 1) == last + 4) {
      last += 4;
      ++groups;
    }
    // 1.250 is a little more than one, 1.250.000 and 1.250,50 are not.
    const bool isThousands = !isPoint(c) || groups > 1 ||
                             (at(last) == U',' && isDigit(at(last + 1), zero));
    if (groups > 0 && isThousands) {
      end = last;
      found.separator = c;
    }
  }
  if (const char32_t c = at(end);
      c != found.separator && isDigit(at(end + 1), zero)) {
    const size_t last = endOf(end + 1);
    // Between two numbers there is a comma too, and 3,5 are no more than two of
    // those that 3,5,8 are.
    const bool isAlone =
        !(from > 1 && text[from - 1] == U',' && isDigit(text[from - 2])) &&
        !(at(last) == U',' && isDigit(at(last + 1)));
    if (isPoint(c) || (c == U',' && (found.separator || isAlone))) {
      found.point = c;
      found.decimals = last - end - 1;
      end = last;
    }
  }
  found.end = end;
  found.hasZerosFirst = first > 1 && text[from] == zero;
  size_t digits = 0;
  for (size_t i = from; i < end; ++i)
    if (isDigit(text[i], zero) && ++digits <= kMostDigits)
      found.whole = found.whole * 10 + (text[i] - zero);
  found.count = digits - found.decimals;
  return found;
}

uint64_t powerOf10(size_t of) {
  uint64_t power = 1;
  while (of-- > 0)
    power *= 10;
  return power;
}

} // namespace

std::vector<PhTextNumber> PhTextNumber::in(std::u32string_view text) {
  std::vector<PhTextNumber> all;
  for (size_t at = 0; at < text.size();) {
    if (!isDigit(text[at])) {
      ++at;
      continue;
    }
    const char32_t zero = isDigit(text[at], U'0') ? U'0' : kWideZero;
    struct Read {
      Digits digits;
      char32_t unit;
      uint64_t of; // that unit
    };
    std::vector<Read> parts{{digitsAt(text, at), 0, 1}};
    size_t end = parts[0].digits.end;
    // Each unit that is followed by less of a smaller one.
    while (parts.back().digits.decimals == 0 && parts.back().digits.isKnown() &&
           end + 1 < text.size() && unitOf(text[end]) > 0 &&
           isDigit(text[end + 1], zero)) {
      const uint64_t unit = unitOf(text[end]);
      if (parts.size() > 1 && parts.back().unit != text[end])
        break;
      const Digits next = digitsAt(text, end + 1);
      const char32_t after = next.end < text.size() ? text[next.end] : 0;
      const uint64_t least = std::max<uint64_t>(unitOf(after), 1);
      if (isOneOf(U"十百千", after) || least >= unit || !next.isKnown() ||
          next.whole / powerOf10(next.decimals) >= unit / least)
        break;
      parts.back().unit = text[end];
      parts.back().of = unit;
      parts.push_back({next, least > 1 ? after : U'\0', least});
      end = next.end;
      if (least == 1)
        break;
    }
    // The last unit is of the number where there are others.
    const size_t from = at;
    at = end;
    if (parts.size() > 1 && parts.back().unit)
      ++at;

    const Digits &last = parts.back().digits;
    PhTextNumber number;
    number._zero = zero;
    number._decimals = static_cast<int>(last.decimals);
    number._afterPoint = powerOf10(std::min(last.decimals, kMostDigits));
    number._point = last.point;
    number._stepsOfOne = static_cast<double>(number._afterPoint) /
                         static_cast<double>(parts.back().of);
    bool isKnown = true, isLong = false;
    for (const auto &[digits, unit, of] : parts) {
      const uint64_t steps =
          of / parts.back().of * (&digits == &last ? 1 : number._afterPoint);
      isKnown = isKnown && digits.isKnown() &&
                digits.whole <= (kMostSteps - 1) / steps &&
                (number._steps += digits.whole * steps) < kMostSteps;
      isLong = isLong || digits.count > 3;
      if (digits.separator)
        number._separator = digits.separator;
      number._parts.push_back({&digits == &last ? 1 : steps,
                               digits.hasZerosFirst ? digits.count : 1, unit});
    }
    if (!isKnown)
      continue;
    // One that is too short to tell is written as most are.
    if (!number._separator && !isLong && parts.size() == 1 &&
        !last.hasZerosFirst)
      number._separator = number._point == U',' ? U'.'
                          : zero == kWideZero   ? U'，'
                                                : U',';
    // A dash is one between two of them.
    size_t begins = from;
    if (from > 0 && isSign(text[from - 1]) &&
        (from == 1 || !(isDigit(text[from - 2]) || isLatin(text[from - 2])))) {
      --begins;
      number._sign = text[begins];
    }
    number._first = static_cast<uint32_t>(begins);
    number._written = text.substr(begins, at - begins);
    all.push_back(std::move(number));
  }
  return all;
}

double PhTextNumber::value() const {
  const double value = static_cast<double>(_steps) / _stepsOfOne;
  return isMinus(_sign) ? -value : value;
}

std::u32string PhTextNumber::between(double from, double progress) const {
  const double to = isMinus(_sign) ? -static_cast<double>(_steps)
                                   : static_cast<double>(_steps);
  const double begins = from * _stepsOfOne;
  const double steps = begins + (to - begins) * progress;
  if (progress == 1.0 || !std::isfinite(steps))
    return _written;
  uint64_t left =
      static_cast<uint64_t>(std::llround(std::min(std::abs(steps), 1e18)));

  std::u32string out;
  if (steps < 0.0 && left > 0)
    out += isMinus(_sign) ? _sign : _zero == kWideZero ? U'－' : U'-';
  else if (_sign && !isMinus(_sign))
    out += _sign;
  const auto add = [&](uint64_t number, size_t fewest, char32_t separator) {
    std::u32string digits; // the last one first
    for (size_t i = 0; number > 0 || i < fewest; ++i, number /= 10) {
      if (separator && i > 0 && i % 3 == 0)
        digits += separator;
      digits += static_cast<char32_t>(_zero + number % 10);
    }
    out.append(digits.rbegin(), digits.rend());
  };
  bool isAny = false;
  for (const Part &part : _parts) {
    const bool isLast = &part == &_parts.back();
    const uint64_t of = left / part.steps;
    left %= part.steps;
    // 1億 has no 0万 after it.
    if (of == 0 && (!isLast || isAny))
      continue;
    const size_t fewest = isAny || _parts.size() == 1 ? part.fewestDigits : 1;
    add(isLast ? of / _afterPoint : of, fewest, _separator);
    if (isLast && _decimals > 0) {
      out += _point;
      add(of % _afterPoint, static_cast<size_t>(_decimals), 0);
    }
    if (part.unit)
      out += part.unit;
    isAny = true;
  }
  return out;
}
