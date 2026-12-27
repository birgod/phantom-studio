#include "timeline/PhKeyCuts.hpp"

#include <animation/PhAnimationChannel.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Interp = PhKeyInterp;

PhAnimationChannel channelOf(std::vector<PhKeyframe> keys) {
  PhAnimationChannel channel;
  channel.setKeys(std::move(keys));
  return channel;
}
PhKeyframe eased(double time, double value, PhTweenEasing easing) {
  PhKeyframe key(time, value, Interp::Eased);
  key.ease.easing = easing;
  return key;
}
PhKeyframe handled(double time, double value, PhVector2f leave,
                   PhVector2f arrive) {
  PhKeyframe key(time, value, Interp::Handles);
  key.ease.leave = leave;
  key.ease.arrive = arrive;
  return key;
}

// How far off it is before the time, with something else from there on.
struct Result {
  double off = 0.0;
  size_t keys = 0;
};
Result cutAt(const PhAnimationChannel &channel, double time) {
  PhKeyCuts::Cut cut = PhKeyCuts::before(channel, time, [&](double at) {
    return PhKeyframe(at, channel.evaluate(at), Interp::Handles);
  });
  Result result{0.0, cut.keys.size()};
  PhKeyframe key(time, channel.evaluate(time), Interp::Eased);
  key.inTangent = cut.inTangent;
  cut.keys.push_back(key);
  cut.keys.emplace_back(time + 0.8, -500.0);
  const PhAnimationChannel made = channelOf(std::move(cut.keys));
  for (int i = 0; i <= 1000; ++i) {
    const double at = time * i / 1000.0;
    result.off = std::max(result.off,
                          std::abs(made.evaluate(at) - channel.evaluate(at)));
  }
  return result;
}

} // namespace

TEST(PhKeyCuts, EveryEaseIsAsItWasUntilThen) {
  for (int e = 0; e <= static_cast<int>(PhTweenEasing::EaseInOutBounce); ++e) {
    const auto easing = static_cast<PhTweenEasing>(e);
    const PhAnimationChannel channel =
        channelOf({eased(0.5, 100.0, easing), {2.5, 1100.0}});
    for (const double part : {0.004, 0.1, 0.3, 0.5, 0.62, 0.9, 0.996}) {
      SCOPED_TRACE(std::to_string(e) + " at " + std::to_string(part));
      const Result result = cutAt(channel, 0.5 + 2.0 * part);
      EXPECT_LE(result.off, 0.6);
      EXPECT_LE(result.keys, 32u);
    }
  }
}

TEST(PhKeyCuts, ACubicStaysOne) {
  for (const PhTweenEasing easing :
       {PhTweenEasing::Linear, PhTweenEasing::SmoothStep,
        PhTweenEasing::EaseOutQuad, PhTweenEasing::EaseInCubic,
        PhTweenEasing::EaseOutCubic, PhTweenEasing::EaseOutBack}) {
    const Result result =
        cutAt(channelOf({eased(0.0, 0.0, easing), {1.0, 1000.0}}), 0.7);
    EXPECT_EQ(result.keys, 1u) << static_cast<int>(easing);
    EXPECT_LE(result.off, 1e-3) << static_cast<int>(easing);
  }
  const PhAnimationChannel both = channelOf(
      {eased(0.0, 0.0, PhTweenEasing::EaseInOutCubic), {1.0, 1000.0}});
  EXPECT_EQ(cutAt(both, 0.4).keys, 1u);
  EXPECT_EQ(cutAt(both, 0.7).keys, 2u);
  EXPECT_LE(cutAt(both, 0.7).off, 1e-3);
}

TEST(PhKeyCuts, HandlesAreCutWhereTheyAre) {
  for (const auto &[leave, arrive] :
       {std::pair{PhVector2f(0.65f, 0.0f), PhVector2f(0.35f, 1.0f)},
        {PhVector2f(0.0f, 0.55f), PhVector2f(0.45f, 1.0f)},
        {PhVector2f(0.7f, -0.9f), PhVector2f(0.3f, 1.8f)}}) {
    const PhAnimationChannel channel =
        channelOf({handled(0.0, 0.0, leave, arrive), {1.0, 1000.0}});
    for (double at = 0.05; at < 1.0; at += 0.05)
      EXPECT_LE(cutAt(channel, at).off, 0.05) << leave.y() << " at " << at;
    EXPECT_EQ(cutAt(channel, 0.8).keys, 1u);
  }
  // Back where it began, which is no part of any way.
  const PhAnimationChannel back = channelOf(
      {handled(0.0, 0.0, {0.3f, -1.0f}, {0.7f, 1.0f}), {1.0, 1000.0}});
  double low = 0.2, high = 1.0;
  for (int i = 0; i < 60; ++i) {
    const double middle = (low + high) / 2.0;
    (back.evaluate(middle) < 0.0 ? low : high) = middle;
  }
  EXPECT_LE(cutAt(back, low).off, 0.05);
  EXPECT_GT(cutAt(back, low).keys, 1u);
}

// One that is worked out from the keys around it does not change with those
// that are no longer there.
TEST(PhKeyCuts, KeysThatWentByTheirNeighboursStayAsTheyWere) {
  const PhAnimationChannel smooth = channelOf(
      {{0.0, 0.0}, {1.0, 100.0}, {2.0, 400.0}, {3.0, 450.0}, {4.0, 450.0}});
  for (const double at : {0.4, 1.0, 1.3, 2.0, 2.5, 3.0, 3.5, 4.0, 5.0})
    EXPECT_LE(cutAt(smooth, at).off, 1e-3) << at;

  PhKeyframe one(0.0, 50.0, Interp::Bezier), other(1.0, 50.0, Interp::Bezier);
  one.outTangent = 300.0;
  other.inTangent = 200.0;
  const PhAnimationChannel bent = channelOf({one, other, {2.0, 80.0}});
  for (const double at : {0.3, 0.9, 1.0, 1.5})
    EXPECT_LE(cutAt(bent, at).off, 1e-3) << at;

  const PhAnimationChannel plain = channelOf({{0.0, 0.0, Interp::Linear},
                                              {1.0, 100.0, Interp::Constant},
                                              {2.0, 0.0, Interp::Linear}});
  for (const double at : {0.5, 1.0, 1.5, 3.0})
    EXPECT_LE(cutAt(plain, at).off, at == 1.5 ? 0.0 : 1e-9) << at;
  EXPECT_TRUE(PhKeyCuts::before(plain, 0.0, {}).keys.empty());
}
