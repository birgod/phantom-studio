#include "core/PhString.hpp"

#include <clocale>
#include <cmath>
#include <string>

#include <gtest/gtest.h>

TEST(PhStringTest, Trim) {
  EXPECT_EQ(PhString::trim("  hello \t\r\n"), "hello");
  EXPECT_EQ(PhString::trim("no-pad"), "no-pad");
  EXPECT_EQ(PhString::trim("   "), "");
  EXPECT_EQ(PhString::trim(""), "");
  EXPECT_EQ(PhString::ltrim("  x  "), "x  ");
  EXPECT_EQ(PhString::rtrim("  x  "), "  x");
  EXPECT_EQ(PhString::trim("__x__", "_"), "x");
}

TEST(PhStringTest, TrimReturnsViewIntoSource) {
  const std::string src = "  abc  ";
  const std::string_view v = PhString::trim(src);
  EXPECT_EQ(v.data(), src.data() + 2);
  EXPECT_EQ(v.size(), 3u);
}

TEST(PhStringTest, Case) {
  EXPECT_EQ(PhString::toLower("MixedCase123"), "mixedcase123");
  EXPECT_EQ(PhString::toUpper("MixedCase123"), "MIXEDCASE123");
  EXPECT_TRUE(
      PhString::equalsIgnoreCase("Sec-WebSocket-Key", "sec-websocket-key"));
  EXPECT_FALSE(PhString::equalsIgnoreCase("abc", "abcd"));
  EXPECT_FALSE(PhString::equalsIgnoreCase("abc", "abd"));
  EXPECT_TRUE(PhString::equalsIgnoreCase("", ""));
}

TEST(PhStringTest, Split) {
  using V = std::vector<std::string_view>;
  EXPECT_EQ(PhString::split("a,b,c", ','), (V{"a", "b", "c"}));
  EXPECT_EQ(PhString::split("a,,c", ','), (V{"a", "c"}));
  EXPECT_EQ(PhString::split("a,,c", ',', true), (V{"a", "", "c"}));
  EXPECT_EQ(PhString::split("", ','), (V{}));
  EXPECT_EQ(PhString::split("solo", ','), (V{"solo"}));
  EXPECT_EQ(PhString::split(",", ',', true), (V{"", ""}));
}

// Numbers are read as std::from_chars reads them, on every platform -- on
// macOS it is not std::from_chars doing the reading.
TEST(PhStringTest, ParseDoubleReadsWhatFromCharsReads) {
  const auto parsed = [](std::string_view text, size_t expectedLength) {
    double value = -1.0;
    EXPECT_EQ(PhString::parseDouble(text, value), expectedLength) << text;
    return value;
  };
  EXPECT_DOUBLE_EQ(parsed("3.14", 4), 3.14);
  EXPECT_DOUBLE_EQ(parsed("-2.5", 4), -2.5);
  EXPECT_DOUBLE_EQ(parsed("1e3", 3), 1000.0);
  EXPECT_DOUBLE_EQ(parsed(".5", 2), 0.5);
  EXPECT_TRUE(std::isinf(parsed("inf", 3)));
  // Up to where the number ends, and no further.
  EXPECT_DOUBLE_EQ(parsed("12abc", 2), 12.0);
  EXPECT_DOUBLE_EQ(parsed("1.5 ", 3), 1.5);
  // Hexadecimal is a zero and something after it.
  EXPECT_DOUBLE_EQ(parsed("0x10", 1), 0.0);

  // Nothing in front of a number but its minus sign; and no number leaves
  // the value as it was.
  EXPECT_DOUBLE_EQ(parsed("", 0), -1.0);
  EXPECT_DOUBLE_EQ(parsed(" 1", 0), -1.0);
  EXPECT_DOUBLE_EQ(parsed("+1", 0), -1.0);
  EXPECT_DOUBLE_EQ(parsed("abc", 0), -1.0);
  EXPECT_DOUBLE_EQ(parsed("-", 0), -1.0);
  // More than a double holds is not a number either.
  EXPECT_DOUBLE_EQ(parsed("1e999", 0), -1.0);
}

// A dot is the point whatever the user's locale says it is.
TEST(PhStringTest, ParseDoubleDoesNotFollowTheLocale) {
  const std::string before = std::setlocale(LC_NUMERIC, nullptr);
  if (!std::setlocale(LC_NUMERIC, "de_DE.UTF-8"))
    GTEST_SKIP() << "no locale with a comma for the point to try";
  double value = 0.0;
  EXPECT_EQ(PhString::parseDouble("3.14", value), 4u);
  EXPECT_DOUBLE_EQ(value, 3.14);
  std::setlocale(LC_NUMERIC, before.c_str());
}
