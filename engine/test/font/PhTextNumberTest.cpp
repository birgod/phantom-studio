#include "font/PhTextNumber.hpp"

#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::vector<std::u32string> writtenIn(std::u32string_view text) {
  std::vector<std::u32string> all;
  for (const PhTextNumber &number : PhTextNumber::in(text)) {
    EXPECT_EQ(text.substr(number.first(), number.count()), number.written());
    all.push_back(number.written());
  }
  return all;
}
using All = std::vector<std::u32string>;

PhTextNumber only(std::u32string_view text) {
  const auto all = PhTextNumber::in(text);
  EXPECT_EQ(all.size(), 1u) << "in " << std::string(text.begin(), text.end());
  return all.empty() ? PhTextNumber() : all[0];
}

} // namespace

TEST(PhTextNumber, IsFoundInAText) {
  EXPECT_EQ(writtenIn(U"売上 1,250,000円"), (All{U"1,250,000"}));
  EXPECT_EQ(writtenIn(U"2026年、+8.4%"), (All{U"2026", U"+8.4"}));
  EXPECT_EQ(writtenIn(U"No numbers. None, really"), All{});
  EXPECT_EQ(writtenIn(U"A 3."), (All{U"3"})) << "the end of a sentence";
  EXPECT_EQ(writtenIn(U"1,2,3"), (All{U"1", U"2", U"3"}));
  EXPECT_EQ(writtenIn(U"12:30"), (All{U"12", U"30"}));
  // Between two of them, and in a name, it is a dash.
  EXPECT_EQ(writtenIn(U"10-20"), (All{U"10", U"20"}));
  EXPECT_EQ(writtenIn(U"COVID-19"), (All{U"19"}));
  EXPECT_EQ(writtenIn(U"前年比-5% −5℃ -7"), (All{U"-5", U"\u22125", U"-7"}));
  // Too many digits to tell it from the next.
  EXPECT_EQ(writtenIn(U"99999999999999999999 and 5"), (All{U"5"}));
}

TEST(PhTextNumber, SeparatorsAreToldFromDecimals) {
  EXPECT_DOUBLE_EQ(only(U"1,250").value(), 1250.0);
  EXPECT_DOUBLE_EQ(only(U"1.250").value(), 1.25);
  EXPECT_DOUBLE_EQ(only(U"1.250.000").value(), 1250000.0);
  EXPECT_DOUBLE_EQ(only(U"1.250,50 €").value(), 1250.5);
  EXPECT_DOUBLE_EQ(only(U"1,250.50").value(), 1250.5);
  EXPECT_DOUBLE_EQ(only(U"3,5").value(), 3.5);
  EXPECT_DOUBLE_EQ(only(U"0,250").value(), 0.25);
  EXPECT_DOUBLE_EQ(only(U"1\u202F234\u202F567").value(), 1234567.0);
  EXPECT_DOUBLE_EQ(only(U"１，２５０人").value(), 1250.0);
  EXPECT_DOUBLE_EQ(only(U"-0.5").value(), -0.5);
}

TEST(PhTextNumber, OthersAreWrittenTheSameWay) {
  const auto half = [](std::u32string_view text) {
    return only(text).between(0.0, 0.5);
  };
  EXPECT_EQ(half(U"1,250,000"), U"625,000");
  EXPECT_EQ(half(U"1250000"), U"625000");
  EXPECT_EQ(half(U"12.50"), U"6.25");
  EXPECT_EQ(half(U"8.0"), U"4.0");
  EXPECT_EQ(half(U"1.250.000,50"), U"625.000,25");
  EXPECT_EQ(half(U"+8.4"), U"+4.2");
  EXPECT_EQ(half(U"\u22128"), U"\u22124");
  EXPECT_EQ(half(U"２，５００"), U"１，２５０");
  EXPECT_EQ(half(U"008"), U"004");
  EXPECT_EQ(half(U"100"), U"50");

  // From more than there are digits for.
  EXPECT_EQ(only(U"0").between(10000.0, 0.0), U"10,000");
  EXPECT_EQ(only(U"2026").between(10000.0, 0.0), U"10000");
  // Through 0, which has no sign.
  EXPECT_EQ(only(U"10").between(-10.0, 0.0), U"-10");
  EXPECT_EQ(only(U"10").between(-10.0, 0.49), U"0");
  EXPECT_EQ(only(U"-10").between(10.0, 0.0), U"10");
}

TEST(PhTextNumber, UnitsOfJapaneseArePartsOfIt) {
  const PhTextNumber number = only(U"売上1億2,500万円");
  EXPECT_EQ(number.written(), U"1億2,500万");
  EXPECT_DOUBLE_EQ(number.value(), 125000000.0);
  EXPECT_EQ(number.between(0.0, 0.0), U"0万");
  EXPECT_EQ(number.between(0.0, 0.5), U"6,250万");
  EXPECT_EQ(number.between(0.0, 0.8), U"1億") << "and not 0万";
  EXPECT_EQ(number.between(0.0, 0.88), U"1億1,000万");
  EXPECT_DOUBLE_EQ(only(U"3万5000").value(), 35000.0);
  EXPECT_EQ(only(U"3万5000").between(0.0, 0.1), U"3500");
  EXPECT_EQ(only(U"2億0500万").between(0.0, 0.5), U"1億0250万");
  EXPECT_DOUBLE_EQ(only(U"2兆3億4万").value(), 2000300040000.0);
  // One is just what is after the number.
  EXPECT_EQ(only(U"1.5億").written(), U"1.5");
  EXPECT_EQ(only(U"30万").written(), U"30");
  // These are none of the units that are known to go together.
  EXPECT_EQ(writtenIn(U"2万3億"), (All{U"2", U"3"}));
  EXPECT_EQ(writtenIn(U"1億5千万"), (All{U"1", U"5"}));
}

TEST(PhTextNumber, AtItsEndItIsAsWritten) {
  for (const std::u32string_view text :
       {U"1,250,000", U"007", U"1億2,500万", U"999999999999999", U"3.14159",
        U"0.1", U"-0", U"1.250.000,50"}) {
    const PhTextNumber number = only(text);
    for (const double from : {0.0, -7.0, 1e300})
      EXPECT_EQ(number.between(from, 1.0), text);
    // A step before that nothing is lost either.
    if (text != U"-0")
      EXPECT_EQ(number.between(0.0, 1.0 - 1e-16), text);
  }
}

TEST(PhTextNumber, NumbersWithoutEndAreNotFollowed) {
  constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
  constexpr double kMost = std::numeric_limits<double>::max();
  const PhTextNumber number = only(U"1,250");
  EXPECT_EQ(number.between(kNone, 0.5), U"1,250");
  EXPECT_EQ(number.between(0.0, kNone), U"1,250");
  EXPECT_LT(number.between(kMost, 0.5).size(), 40u);
  EXPECT_LT(number.between(0.0, -kMost).size(), 40u);
  EXPECT_LT(only(U"0.00000000000001").between(1e17, 0.0).size(), 40u);
}
