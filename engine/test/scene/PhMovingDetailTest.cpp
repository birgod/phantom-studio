#include <scene/PhMovingDetail.hpp>

#include <cstdint>

#include <gtest/gtest.h>

// How coarse a view is while it is being moved.
namespace {

constexpr int64_t kMs = 1'000'000;
constexpr int64_t kPeriod = 16'666'667;

struct View {
  PhMovingDetail detail;
  int64_t now = 1000 * kMs;
  float shown = 1.0f;

  // `count` pictures, each so long after the one before.
  float move(int count, int64_t ms, bool isLate = true) {
    for (int i = 0; i < count; ++i) {
      now += ms * kMs;
      shown = detail.next(true, isLate, now, kPeriod);
    }
    return shown;
  }
  float rest(int64_t ms) {
    now += ms * kMs;
    return shown = detail.next(false, false, now, kPeriod);
  }
};

} // namespace

TEST(PhMovingDetailTest, WhatKeepsUpIsDrawnInFull) {
  View view;
  EXPECT_EQ(view.move(200, 17), 1.0f);
  // Nor does a hitch make it coarse, or a few of them.
  for (int i = 0; i < 20; ++i) {
    EXPECT_EQ(view.move(1, 120), 1.0f);
    EXPECT_EQ(view.move(2, 17), 1.0f);
  }
}

TEST(PhMovingDetailTest, WhatComesLateIsCoarserStepByStep) {
  View view;
  float last = 1.0f;
  EXPECT_EQ(view.move(3, 35), 1.0f);
  for (int i = 0; i < 40; ++i) {
    const float now = view.move(1, 35);
    EXPECT_GE(now, last);
    EXPECT_LE(now, last * 1.5f);
    last = now;
  }
  EXPECT_EQ(last, PhMovingDetail::kCoarsest);
  // And stays so for as long as it moves: no going back and forth.
  EXPECT_EQ(view.move(100, 17), last);
}

// A hand that moves in steps, or slowly, is not a GPU that is slow.
TEST(PhMovingDetailTest, WhoMovesItSlowlySeesItInFull) {
  View view;
  EXPECT_EQ(view.move(50, 60, false), 1.0f);
}

TEST(PhMovingDetailTest, AtRestItIsOwedInFull) {
  View view;
  ASSERT_GT(view.move(20, 50), 1.0f);
  const float coarse = view.shown;
  // Drawn again for another reason before it rests: as it was.
  EXPECT_FALSE(view.detail.isOwed(view.now + 100 * kMs));
  EXPECT_EQ(view.rest(100), coarse);
  EXPECT_FALSE(view.detail.isOwed(view.now + 100 * kMs));
  EXPECT_TRUE(view.detail.isOwed(view.now + 200 * kMs));
  EXPECT_EQ(view.rest(200), 1.0f);
  EXPECT_FALSE(view.detail.isOwed(view.now + 10'000 * kMs));
}

// It does not start all over each time, nor stay coarse where that is no more
// needed.
TEST(PhMovingDetailTest, TheNextTimeItBeginsALittleFiner) {
  View view;
  float last = view.move(60, 50);
  ASSERT_EQ(last, PhMovingDetail::kCoarsest);
  while (last > 1.0f) {
    EXPECT_EQ(view.rest(400), 1.0f);
    const float now = view.move(10, 17);
    ASSERT_LT(now, last);
    EXPECT_GE(now, last / 1.5f - 0.01f);
    last = now;
  }
}