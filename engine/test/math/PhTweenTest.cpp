#include <math/PhTween.hpp>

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
