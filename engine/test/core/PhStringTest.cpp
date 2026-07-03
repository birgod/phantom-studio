#include "PhString.hpp"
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
  EXPECT_TRUE(PhString::equalsIgnoreCase("Sec-WebSocket-Key", "sec-websocket-key"));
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
