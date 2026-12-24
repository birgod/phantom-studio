#include <math/PhTween.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <gtest/gtest.h>

TEST(PhTweenTest, ClampProgress) {
  EXPECT_DOUBLE_EQ(PhTween::clamp01(-1.0), 0.0);
  EXPECT_DOUBLE_EQ(PhTween::clamp01(0.5), 0.5);
  EXPECT_DOUBLE_EQ(PhTween::clamp01(2.0), 1.0);
}

TEST(PhTweenTest, EvaluatesLinearRange) {
  EXPECT_DOUBLE_EQ(PhTween::evaluate(10.0, 20.0, 0.25, PhTweenEasing::Linear),
                   12.5);
}

TEST(PhTweenTest, EvaluatesQuadraticEase) {
  EXPECT_DOUBLE_EQ(PhTween::evaluate(0.0, 8.0, 0.5, PhTweenEasing::EaseInQuad),
                   2.0);
  EXPECT_DOUBLE_EQ(PhTween::evaluate(0.0, 8.0, 0.5, PhTweenEasing::EaseOutQuad),
                   6.0);
}

namespace {
constexpr int kFirstFamily = static_cast<int>(PhTweenEasing::EaseInQuad);
constexpr int kLast = static_cast<int>(PhTweenEasing::EaseInOutBounce);
} // namespace

TEST(PhTweenTest, EveryEasingGoesFromTheOneToTheOther) {
  for (int i = 0; i <= kLast; ++i) {
    const auto easing = static_cast<PhTweenEasing>(i);
    EXPECT_NEAR(PhTween::ease(0.0, easing), 0.0, 1e-12) << i;
    EXPECT_NEAR(PhTween::ease(1.0, easing), 1.0, 1e-12) << i;
    // Without a jump on the way.
    for (int step = 0; step < 1000; ++step)
      EXPECT_LT(std::abs(PhTween::ease((step + 1) / 1000.0, easing) -
                         PhTween::ease(step / 1000.0, easing)),
                0.05)
          << i << " at " << step;
  }
}

// Easing out is easing in the other way around, and both are half of each.
TEST(PhTweenTest, InOutAndBothAreOneFamily) {
  for (int i = kFirstFamily; i <= kLast; i += 3)
    for (const double t : {0.1, 0.3, 0.45, 0.7}) {
      const auto at = [i](int which, double time) {
        return PhTween::ease(time, static_cast<PhTweenEasing>(i + which));
      };
      EXPECT_NEAR(at(1, t), 1.0 - at(0, 1.0 - t), 1e-12) << i;
      EXPECT_NEAR(at(2, t / 2.0), at(0, t) / 2.0, 1e-12) << i;
      EXPECT_NEAR(at(2, 0.5 + t / 2.0), 0.5 + at(1, t) / 2.0, 1e-12) << i;
    }
}

TEST(PhTweenTest, SomeGoPastTheirEndsAndBounceDoesNot) {
  const auto range = [](PhTweenEasing easing) {
    std::pair<double, double> low_high{0.0, 0.0};
    for (int step = 0; step <= 1000; ++step) {
      const double at = PhTween::ease(step / 1000.0, easing);
      low_high.first = std::min(low_high.first, at);
      low_high.second = std::max(low_high.second, at);
    }
    return low_high;
  };
  EXPECT_NEAR(range(PhTweenEasing::EaseInBack).first, -0.1, 1e-3);
  EXPECT_NEAR(range(PhTweenEasing::EaseOutBack).second, 1.1, 1e-3);
  EXPECT_GT(range(PhTweenEasing::EaseOutElastic).second, 1.3);
  EXPECT_DOUBLE_EQ(range(PhTweenEasing::EaseOutBounce).first, 0.0);
  EXPECT_DOUBLE_EQ(range(PhTweenEasing::EaseOutBounce).second, 1.0);
}

TEST(PhTweenTest, ABezierIsCssOne) {
  const PhVector2f a(0.25f, 0.1f), b(0.25f, 1.0f); // "ease"
  EXPECT_NEAR(PhTween::bezier(0.5, a, b), 0.8024, 1e-4);
  EXPECT_NEAR(PhTween::bezier(0.0, a, b), 0.0, 1e-12);
  EXPECT_NEAR(PhTween::bezier(1.0, a, b), 1.0, 1e-12);
  for (const double t : {0.1, 0.4, 0.8}) {
    EXPECT_NEAR(PhTween::bezier(t, {0.3f, 0.3f}, {0.6f, 0.6f}), t, 1e-6);
    // Level or upright on the way, where a step by the slope goes nowhere; and
    // handles past the ends of the time, which are held to them.
    const double upright = PhTween::bezier(t, {1.0f, 0.0f}, {0.0f, 1.0f});
    EXPECT_NEAR(upright,
                1.0 - PhTween::bezier(1.0 - t, {1.0f, 0.0f}, {0.0f, 1.0f}),
                1e-6);
    EXPECT_NEAR(PhTween::bezier(t, {9.0f, 0.0f}, {-9.0f, 1.0f}), upright, 1e-9);
  }
  EXPECT_LT(PhTween::bezier(0.2, {0.36f, 0.0f}, {0.66f, -0.56f}), 0.0);
}
