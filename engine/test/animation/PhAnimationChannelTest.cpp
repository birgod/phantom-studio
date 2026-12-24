#include <animation/PhAnimationChannel.hpp>

#include <algorithm>
#include <cmath>

#include <gtest/gtest.h>

TEST(PhAnimationChannelTest, EmptyChannelIsZero) {
  PhAnimationChannel ch;
  EXPECT_TRUE(ch.empty());
  EXPECT_DOUBLE_EQ(ch.evaluate(0.0), 0.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(10.0), 0.0);
}

TEST(PhAnimationChannelTest, SingleKeyHoldsEverywhere) {
  PhAnimationChannel ch;
  ch.insertKey({1.0, 5.0});
  EXPECT_DOUBLE_EQ(ch.evaluate(-3.0), 5.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(1.0), 5.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(99.0), 5.0);
}

TEST(PhAnimationChannelTest, EndsAreClamped) {
  PhAnimationChannel ch;
  ch.insertKey({0.0, 0.0, PhKeyInterp::Linear});
  ch.insertKey({2.0, 10.0, PhKeyInterp::Linear});
  EXPECT_DOUBLE_EQ(ch.evaluate(-1.0), 0.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(3.0), 10.0);
}

TEST(PhAnimationChannelTest, LinearInterpolation) {
  PhAnimationChannel ch;
  ch.insertKey({0.0, 0.0, PhKeyInterp::Linear});
  ch.insertKey({2.0, 10.0, PhKeyInterp::Linear});
  EXPECT_DOUBLE_EQ(ch.evaluate(0.0), 0.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(1.0), 5.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(2.0), 10.0);
}

TEST(PhAnimationChannelTest, ConstantHoldsLeftValue) {
  PhAnimationChannel ch;
  ch.insertKey({0.0, 3.0, PhKeyInterp::Constant});
  ch.insertKey({1.0, 8.0, PhKeyInterp::Constant});
  EXPECT_DOUBLE_EQ(ch.evaluate(0.0), 3.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(0.99), 3.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(1.0), 8.0);
}

TEST(PhAnimationChannelTest, InterpolatorsPassThroughKeys) {
  // Any Hermite-based interpolation must pass exactly through its keyframes.
  for (auto interp : {PhKeyInterp::Bezier, PhKeyInterp::Auto}) {
    PhAnimationChannel ch;
    ch.insertKey({0.0, 1.0, interp});
    ch.insertKey({1.0, 4.0, interp});
    ch.insertKey({2.0, 2.0, interp});
    EXPECT_NEAR(ch.evaluate(0.0), 1.0, 1e-9);
    EXPECT_NEAR(ch.evaluate(1.0), 4.0, 1e-9);
    EXPECT_NEAR(ch.evaluate(2.0), 2.0, 1e-9);
  }
}

// A light that has gone out would else come on again, or go below none.
TEST(PhAnimationChannelTest, AutoNeverGoesPastItsKeys) {
  PhAnimationChannel ch;
  ch.setKeys({{0.0, 40.0},
              {0.25, 14.0},
              {0.9, 0.0},
              {3.0, 0.0},
              {3.1, 9.0},
              {5.0, 9.5},
              {8.0, 2.0}});
  const auto &keys = ch.keys();
  for (size_t i = 0; i + 1 < keys.size(); ++i) {
    const auto [low, high] = std::minmax(keys[i].value, keys[i + 1].value);
    double last = keys[i].value;
    for (int step = 0; step <= 100; ++step) {
      const double value =
          ch.evaluate(std::lerp(keys[i].time, keys[i + 1].time, step / 100.0));
      EXPECT_GE(value, low - 1e-9) << i << " " << step;
      EXPECT_LE(value, high + 1e-9) << i << " " << step;
      // Nor back on the way.
      EXPECT_GE((value - last) * (keys[i + 1].value - keys[i].value), -1e-9)
          << i << " " << step;
      last = value;
    }
  }
}

TEST(PhAnimationChannelTest, AutoGoesOnThroughAKeyWithoutAKink) {
  PhAnimationChannel ch;
  ch.setKeys({{0.0, 0.0}, {1.0, 1.0}, {2.0, 3.0}, {3.0, 4.0}});
  constexpr double kStep = 1e-4;
  for (const double at : {1.0, 2.0}) {
    const double before = (ch.evaluate(at) - ch.evaluate(at - kStep)) / kStep;
    const double after = (ch.evaluate(at + kStep) - ch.evaluate(at)) / kStep;
    EXPECT_NEAR(before, 1.5, 1e-3);
    EXPECT_NEAR(after, 1.5, 1e-3);
  }
}

TEST(PhAnimationChannelTest, InsertKeepsOrderAndReplaces) {
  PhAnimationChannel ch;
  ch.insertKey({2.0, 20.0, PhKeyInterp::Linear});
  ch.insertKey({0.0, 0.0, PhKeyInterp::Linear});
  ch.insertKey({1.0, 10.0, PhKeyInterp::Linear});
  ASSERT_EQ(ch.keyCount(), 3u);
  EXPECT_DOUBLE_EQ(ch.keys()[0].time, 0.0);
  EXPECT_DOUBLE_EQ(ch.keys()[1].time, 1.0);
  EXPECT_DOUBLE_EQ(ch.keys()[2].time, 2.0);

  // Same time replaces rather than duplicating.
  ch.insertKey({1.0, 99.0, PhKeyInterp::Linear});
  EXPECT_EQ(ch.keyCount(), 3u);
  EXPECT_DOUBLE_EQ(ch.evaluate(1.0), 99.0);
}

TEST(PhAnimationChannelTest, StartEndTime) {
  PhAnimationChannel ch;
  ch.insertKey({1.5, 0.0});
  ch.insertKey({4.0, 0.0});
  EXPECT_DOUBLE_EQ(ch.startTime(), 1.5);
  EXPECT_DOUBLE_EQ(ch.endTime(), 4.0);
}

TEST(PhAnimationChannelTest, AnEasedKeyLeadsOnByItsFunction) {
  PhKeyframe key(1.0, 10.0, PhKeyInterp::Eased);
  key.ease.easing = PhTweenEasing::EaseInQuad;
  PhAnimationChannel ch;
  ch.setKeys({key, {3.0, 20.0, PhKeyInterp::Linear}, {4.0, 0.0}});
  EXPECT_DOUBLE_EQ(ch.evaluate(1.0), 10.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(2.0), 12.5);
  EXPECT_DOUBLE_EQ(ch.evaluate(3.0), 20.0);
  EXPECT_DOUBLE_EQ(ch.evaluate(3.5), 10.0) << "the next goes its own way";

  key.ease.easing = PhTweenEasing::EaseOutBack;
  ch.insertKey(key);
  EXPECT_GT(ch.evaluate(2.4), 20.0);

  // Handles; as they are at first, as SmoothStep.
  key.interp = PhKeyInterp::Handles;
  ch.insertKey(key);
  EXPECT_NEAR(ch.evaluate(1.5), 10.0 + 10.0 * 0.15625, 1e-6);
  key.ease.leave = {0.0f, 1.0f};
  key.ease.arrive = {0.0f, 1.0f};
  ch.insertKey(key);
  EXPECT_GT(ch.evaluate(1.2), 17.0);
}

// The handles a named easing is turned into are nearly it.
TEST(PhAnimationChannelTest, HandlesAreLikeTheEasingTheyBeginAs) {
  for (int i = 0; i < static_cast<int>(PhTweenEasing::EaseInElastic); ++i) {
    const auto easing = static_cast<PhTweenEasing>(i);
    const PhKeyEase ease = PhKeyEase::like(easing);
    EXPECT_EQ(ease.easing, easing);
    double off = 0.0;
    for (int step = 0; step <= 100; ++step) {
      const double t = step / 100.0;
      off = std::max(off, std::abs(PhTween::bezier(t, ease.leave, ease.arrive) -
                                   PhTween::ease(t, easing)));
    }
    EXPECT_LT(off, 0.06) << i;
  }
}

TEST(PhAnimationChannelTest, APlaceIsAmongTheKeysWhateverTheirValues) {
  PhAnimationChannel ch;
  EXPECT_EQ(ch.placeAt(1.0).key, 0u);
  ch.setKeys({{1.0, 0.0, PhKeyInterp::Linear},
              {2.0, 0.0, PhKeyInterp::Constant},
              {4.0, 0.0},
              {5.0, 0.0},
              {8.0, 0.0}});
  const auto is = [&](double time, size_t key, double progress) {
    const PhAnimationChannel::Place place = ch.placeAt(time);
    EXPECT_EQ(place.key, key) << time;
    EXPECT_NEAR(place.progress, progress, 1e-9) << time;
  };
  is(0.0, 0, 0.0);
  is(1.25, 0, 0.25);
  is(3.0, 1, 0.0);
  EXPECT_NEAR(ch.placeAt(3.0).part, 0.5, 1e-9);
  is(9.0, 4, 0.0);
  // Smooth keys go through each at one speed, and never back.
  const auto at = [&](double time) {
    const PhAnimationChannel::Place place = ch.placeAt(time);
    return static_cast<double>(place.key) + place.progress;
  };
  const double before = (at(5.0) - at(4.999)) / 0.001;
  const double after = (at(5.001) - at(5.0)) / 0.001;
  EXPECT_NEAR(before, after, 0.01);
  for (int i = 0; i < 400; ++i)
    EXPECT_LE(at(4.0 + i / 100.0), at(4.0 + (i + 1) / 100.0) + 1e-9) << i;
}
