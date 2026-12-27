#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Small letters over others, or to the right of them in lines that go down,
// which say how those are read. Or a dot at each of those, for emphasis.
struct PhRuby {
  uint32_t from = 0; // which characters of the text it is of (phDecodeUtf8)
  uint32_t count = 0;
  std::u32string text;     // none for dots
  bool isEmphasis = false; // dots

  bool operator==(const PhRuby &) const = default;
};

struct PhRubyText {
  std::string text;           // without them
  std::vector<PhRuby> rubies; // in order, none within another
};

// Reads them from a text that has them written as Japanese plain text does:
// 漢字《かんじ》 is of the Chinese characters right before it, and with
// ｜ or | before the first of them of any others: ｜Tokyo《とうきょう》. What
// is in two of the brackets, 《《so》》, has dots.
// What is not written so stays as it is.
PH_API PhRubyText phReadRuby(const std::string &utf8);
