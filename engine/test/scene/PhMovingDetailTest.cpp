#include <scene/PhMovingDetail.hpp>

#include <cstdint>

#include <gtest/gtest.h>

// How much of a view is drawn while it is being moved.
namespace {

using Detail = PhMovingDetail::Detail;
constexpr int64_t kMs = 1'000'000;
constexpr int64_t kPeriod = 16'666'667;
constexpr Detail kFull;
constexpr Detail kLeast{4.0f, 0.5f};

// Of a pixel it is shown in.
float errorOf(const Detail &detail) {
  return detail.coarseness / detail.resolution;
}

struct View {
  PhMovingDetail detail;
  PhViewQuality quality = PhViewQuality::Auto;
  int64_t now = 1000 * kMs;
  Detail shown;

  // `count` pictures, each so long after the one before.
  Detail move(int count, int64_t ms, bool isLate = true) {
    for (int i = 0; i < count; ++i) {
      now += ms * kMs;
      shown = detail.next(quality, true, isLate, now, kPeriod);
    }
    return shown;
  }
  Detail rest(int64_t ms) {
    now += ms * kMs;
    return shown = detail.next(quality, false, false, now, kPeriod);
  }
};

} // namespace

TEST(PhMovingDetailTest, WhatKeepsUpIsDrawnInFull) {
  View view;
  EXPECT_EQ(view.move(200, 17), kFull);
  // Nor does a hitch make it coarse, or a few of them.
  for (int i = 0; i < 20; ++i) {
    EXPECT_EQ(view.move(1, 120), kFull);
    EXPECT_EQ(view.move(2, 17), kFull);
  }
}

TEST(PhMovingDetailTest, WhatComesLateIsCoarserStepByStep) {
  View view;
  Detail last;
  EXPECT_EQ(view.move(3, 35), kFull);
  for (int i = 0; i < 40; ++i) {
    const Detail now = view.move(1, 35);
    EXPECT_GE(errorOf(now), errorOf(last));
    EXPECT_LE(errorOf(now), errorOf(last) * 2.0f);
    // Fewer pixels only once fewer triangles are not enough.
    if (now.resolution < 1.0f) {
      EXPECT_GE(last.coarseness, 4.0f);
    }
    last = now;
  }
  EXPECT_EQ(last, kLeast);
  // And stays so for as long as it moves: no going back and forth.
  EXPECT_EQ(view.move(100, 17), last);
}

// A hand that moves in steps, or slowly, is not a GPU that is slow.
TEST(PhMovingDetailTest, WhoMovesItSlowlySeesItInFull) {
  View view;
  EXPECT_EQ(view.move(50, 60, false), kFull);
}

TEST(PhMovingDetailTest, AtRestItIsOwedInFull) {
  View view;
  ASSERT_NE(view.move(20, 50), kFull);
  const Detail coarse = view.shown;
  // Drawn again for another reason before it rests: as it was.
  EXPECT_FALSE(view.detail.isOwed(view.now + 100 * kMs));
  EXPECT_EQ(view.rest(100), coarse);
  EXPECT_FALSE(view.detail.isOwed(view.now + 100 * kMs));
  EXPECT_TRUE(view.detail.isOwed(view.now + 200 * kMs));
  EXPECT_EQ(view.rest(200), kFull);
  EXPECT_FALSE(view.detail.isOwed(view.now + 10'000 * kMs));
}

// It does not start all over each time, nor stay coarse where that is no more
// needed.
TEST(PhMovingDetailTest, TheNextTimeItBeginsALittleFiner) {
  View view;
  ASSERT_EQ(view.move(60, 50), kLeast);
  // That was still too much for it: no finer.
  EXPECT_EQ(view.rest(400), kFull);
  Detail last = view.move(10, 17);
  EXPECT_EQ(last, kLeast);
  while (last != kFull) {
    EXPECT_EQ(view.rest(400), kFull);
    const Detail now = view.move(10, 17);
    ASSERT_LT(errorOf(now), errorOf(last));
    EXPECT_GE(errorOf(now), errorOf(last) / 2.0f);
    last = now;
  }
}

TEST(PhMovingDetailTest, HighIsAlwaysInFull) {
  View view;
  view.quality = PhViewQuality::High;
  EXPECT_EQ(view.move(60, 50), kFull);
  EXPECT_FALSE(view.detail.isOwed(view.now + 1000 * kMs));
}

// Also at rest, and coarser still as it moves.
TEST(PhMovingDetailTest, FastNeverIs) {
  View view;
  view.quality = PhViewQuality::Fast;
  const Detail still = PhMovingDetail::atRest(PhViewQuality::Fast);
  EXPECT_NE(still, kFull);
  EXPECT_EQ(view.rest(0), still);
  EXPECT_FALSE(view.detail.isOwed(view.now + 1000 * kMs));
  EXPECT_EQ(view.move(200, 17), still);
  EXPECT_EQ(view.move(60, 50), kLeast);
  EXPECT_TRUE(view.detail.isOwed(view.now + 1000 * kMs));
  EXPECT_EQ(view.rest(400), still);
}

// Another quality counts from the next picture on, whatever went before.
TEST(PhMovingDetailTest, AnotherQualityIsThereAtOnce) {
  View view;
  ASSERT_EQ(view.move(60, 50), kLeast);
  view.quality = PhViewQuality::High;
  EXPECT_EQ(view.rest(10), kFull);
  view.quality = PhViewQuality::Auto;
  EXPECT_EQ(view.move(1, 17), kFull);
}
