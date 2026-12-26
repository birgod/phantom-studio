#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A number as it is written in a text, and others written the same way: with
// its separators, as many decimals and its kind of digits. "007" has three
// digits at least. One that is parted by the units of Chinese and Japanese, as
// 1億2,500万, is one number.
class PH_API PhTextNumber {
public:
  // Which of the characters of the text it is.
  uint32_t first() const { return _first; }
  uint32_t count() const { return static_cast<uint32_t>(_written.size()); }
  const std::u32string &written() const { return _written; }
  double value() const;

  // The one so much of the way from another to this: at 1 as it is written.
  std::u32string between(double from, double progress) const;

  // All of a text from its beginning on. One of more digits than can be told
  // from the next is none.
  static std::vector<PhTextNumber> in(std::u32string_view text);

private:
  // What is before a unit, or all of it. In steps, 1 of its last digit.
  struct Part {
    uint64_t steps = 1;
    size_t fewestDigits = 1;
    char32_t unit = 0;
  };
  std::u32string _written;
  uint32_t _first = 0;
  std::vector<Part> _parts;
  uint64_t _steps = 0;      // how many it is of them
  double _stepsOfOne = 1.0; // and how many 1 is
  uint64_t _afterPoint = 1; // and one of the last part
  int _decimals = 0;
  char32_t _zero = U'0', _sign = 0, _separator = 0, _point = 0;
};
