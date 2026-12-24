// Another machine's clock, from answers that took their time.

#include "core/PhClockFollower.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <random>

#include <gtest/gtest.h>

namespace {

constexpr int64_t kUs = 1'000;
constexpr int64_t kMs = 1'000'000;
constexpr int64_t kSecond = 1'000'000'000;

// The other machine: ahead by hours, and its crystal a little fast.
struct Other {
  int64_t aheadNs = 7'654 * kSecond + 321;
  double ppm = 35.0;
  int64_t at(int64_t hereNs) const {
    return hereNs + aheadNs +
           std::llround(static_cast<double>(hereNs) * ppm * 1e-6);
  }
};

struct Exchange {
  PhClockFollower follower;
  Other other;
  int64_t now = 3 * kSecond;

  // The question on its way for `there`, the answer for `back`.
  void ask(int64_t there, int64_t back) {
    const int64_t asked = now;
    const int64_t got = asked + there;
    const int64_t said = got + 20 * kUs;
    now = said + back;
    follower.note(asked, other.at(got), other.at(said), now);
  }
  int64_t error() const { return follower.there(now) - other.at(now); }
};

TEST(PhClockFollowerTest, TheFirstAnswerSetsIt) {
  Exchange two;
  EXPECT_FALSE(two.follower.isKnown());
  two.ask(100 * kUs, 100 * kUs);
  ASSERT_TRUE(two.follower.isKnown());
  EXPECT_LT(std::abs(two.error()), 1 * kUs);
  EXPECT_NEAR(static_cast<double>(two.follower.roundTripNs()), 200.0 * kUs,
              1.0 * kUs);
}

TEST(PhClockFollowerTest, AnswersHeldUpCountForLittle) {
  // Most of them quick; one in three held up for milliseconds, one way only.
  Exchange two;
  std::mt19937 random(7);
  std::uniform_int_distribution<int64_t> quick(80 * kUs, 160 * kUs);
  std::uniform_int_distribution<int64_t> slow(1 * kMs, 9 * kMs);
  int64_t worst = 0;
  for (int i = 0; i < 400; ++i) {
    const bool heldUp = random() % 3 == 0;
    two.ask(quick(random) + (heldUp ? slow(random) : 0), quick(random));
    two.now += 250 * kMs;
    if (i > 40)
      worst = std::max(worst, std::abs(two.error()));
  }
  EXPECT_LT(worst, 60 * kUs);
  EXPECT_NEAR(two.follower.driftPpm(), 35.0, 5.0);
  EXPECT_LT(two.follower.uncertaintyNs(two.now), 250 * kUs);
}

TEST(PhClockFollowerTest, ItGoesOnByItselfWhereNoAnswerComes) {
  Exchange two;
  for (int i = 0; i < 80; ++i) {
    two.ask(100 * kUs, 100 * kUs);
    two.now += 250 * kMs;
  }
  two.now += 600 * kSecond;
  // By its own crystal it would be 21 ms off by now.
  EXPECT_LT(std::abs(two.error()), 1 * kMs);
}

TEST(PhClockFollowerTest, ItNeverRunsBackwardsNorJumpsByALittle) {
  Exchange two;
  two.ask(20 * kMs, 100 * kUs); // 10 ms off, and nothing better known
  EXPECT_GT(std::abs(two.error()), 9 * kMs);
  int64_t last = two.follower.there(two.now);
  int64_t lastHere = two.now;
  // Six seconds: enough to know the drift, too.
  for (int i = 0; i < 120; ++i) {
    two.ask(100 * kUs, 100 * kUs);
    for (int step = 0; step < 25; ++step) {
      two.now += 2 * kMs;
      const int64_t there = two.follower.there(two.now);
      const auto passed = static_cast<double>(two.now - lastHere);
      EXPECT_NEAR(static_cast<double>(there - last) / passed, 1.0, 0.006);
      last = there;
      lastHere = two.now;
    }
  }
  EXPECT_LT(std::abs(two.error()), 50 * kUs);
}

TEST(PhClockFollowerTest, AnotherClockIsTakenUpAtOnce) {
  Exchange two;
  for (int i = 0; i < 40; ++i) {
    two.ask(100 * kUs, 100 * kUs);
    two.now += 250 * kMs;
  }
  two.other.aheadNs = -40 * kSecond; // the other was started anew
  for (int i = 0; i < 4; ++i)
    two.ask(100 * kUs, 100 * kUs);
  EXPECT_LT(std::abs(two.error()), 200 * kUs);
}

TEST(PhClockFollowerTest, WhatCannotBeIsLeftOut) {
  PhClockFollower follower;
  follower.note(100, 500, 400, 200); // answered before it was asked
  follower.note(200, 500, 500, 100);
  follower.note(100, 500, 900, 200); // longer at the other than away
  EXPECT_FALSE(follower.isKnown());
}

} // namespace
