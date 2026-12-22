// The nodes that make another value of a value over time or by a drawing:
// Smooth, Spring, Rate, Value Delay, Curve Map and Gradient Map.

#include <core/PhColor.hpp>
#include <graph/nodes/math/PhCurveMapNode.hpp>
#include <graph/nodes/math/PhGradientMapNode.hpp>
#include <graph/nodes/math/PhRateNode.hpp>
#include <graph/nodes/math/PhSmoothNode.hpp>
#include <graph/nodes/math/PhSpringNode.hpp>
#include <graph/nodes/time/PhValueDelayNode.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

PhVariant vector(float x, float y, float z) {
  return PhVariant(std::make_shared<PhVector3f>(x, y, z));
}

// Turned about the z axis.
PhVariant turned(double degrees) {
  const double half = degrees * 3.14159265358979 / 360.0;
  return PhVariant(std::make_shared<PhQuaternionf>(
      static_cast<float>(std::cos(half)), 0.0f, 0.0f,
      static_cast<float>(std::sin(half))));
}
double degreesOf(const PhVariant &value) {
  const auto q = value.getAs<PhQuaternionf>();
  if (!q)
    return std::numeric_limits<double>::quiet_NaN();
  return 2.0 * std::atan2(q->z(), q->w()) * 180.0 / 3.14159265358979;
}

template <typename T> class PhValueNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    node = add<T>(scene);
  }

  void give(PhVariant value) {
    node->findInput("value")->setValue(std::move(value));
  }
  void run(double seconds, double step = 0.01) {
    const int steps = static_cast<int>(std::lround(seconds / step));
    for (int i = 0; i < steps; ++i)
      scene.update(step);
  }
  const PhVariant &out(const char *output = "out") const {
    return node->findOutput(output)->value();
  }
  double number(const char *output = "out") const {
    return out(output).toReal();
  }

  PhGraphScene scene;
  T *node = nullptr;
};

using PhSmoothNodeTest = PhValueNodeTest<PhSmoothNode>;
using PhSpringNodeTest = PhValueNodeTest<PhSpringNode>;
using PhRateNodeTest = PhValueNodeTest<PhRateNode>;
using PhValueDelayNodeTest = PhValueNodeTest<PhValueDelayNode>;
using PhCurveMapNodeTest = PhValueNodeTest<PhCurveMapNode>;
using PhGradientMapNodeTest = PhValueNodeTest<PhGradientMapNode>;

} // namespace

// Smooth

TEST_F(PhSmoothNodeTest, StartsAtTheFirstValue) {
  give(5.0);
  scene.start();
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 5.0);
  EXPECT_FALSE(node->needsGraphTick());
  scene.stop();
}

TEST_F(PhSmoothNodeTest, IsNearlyThereAfterTheTimeSet) {
  node->setRiseTime(0.5);
  node->setFallTime(0.1);
  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  run(0.25);
  EXPECT_NEAR(number(), 1.0 - std::exp(-1.5), 1e-6);
  run(0.25);
  EXPECT_NEAR(number(), 0.95, 0.001);
  run(2.0);
  EXPECT_DOUBLE_EQ(number(), 1.0) << "all of the way in the end";
  EXPECT_FALSE(node->needsGraphTick()) << "and at rest";

  give(0.0);
  run(0.1);
  EXPECT_NEAR(number(), 0.05, 0.001) << "down by its own time";
  scene.stop();
}

TEST_F(PhSmoothNodeTest, GoesTheSameWayAtAnyFrameRate) {
  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  run(0.2, 0.01);
  const double fine = number();
  scene.stop();

  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  run(0.2, 0.1);
  EXPECT_NEAR(number(), fine, 1e-9);
  scene.stop();
}

TEST_F(PhSmoothNodeTest, ALongRestIsNoTimeToMakeUpFor) {
  give(0.0);
  scene.start();
  run(5.0, 0.1);
  give(1.0);
  run(0.01);
  EXPECT_NEAR(number(), -std::expm1(-3.0 * 0.01 / 0.3), 1e-9);
  scene.stop();
}

TEST_F(PhSmoothNodeTest, NoTimeGoesThereAtOnce) {
  node->setRiseTime(0.0);
  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 1.0);
  scene.stop();
}

TEST_F(PhSmoothNodeTest, KeepsWhatKindOfValueItIs) {
  give(PhVariant(std::make_shared<PhColor>(0.0f, 0.0f, 0.0f, 1.0f)));
  scene.start();
  run(0.01);
  give(PhVariant(std::make_shared<PhColor>(1.0f, 0.0f, 0.0f, 1.0f)));
  run(0.1);
  const auto color = out().getAs<PhColor>();
  ASSERT_TRUE(color);
  EXPECT_GT(color->r, 0.1f);
  EXPECT_LT(color->r, 0.9f);
  EXPECT_FLOAT_EQ(color->a, 1.0f);

  give(vector(1.0f, 2.0f, 3.0f));
  run(0.01);
  const auto v = out().getAs<PhVector3f>();
  ASSERT_TRUE(v) << "another kind of value starts over";
  EXPECT_FLOAT_EQ(v->z(), 3.0f);
  scene.stop();
}

TEST_F(PhSmoothNodeTest, ATruthValueFades) {
  give(false);
  scene.start();
  run(0.01);
  give(true);
  run(0.1);
  EXPECT_GT(number(), 0.1);
  EXPECT_LT(number(), 0.9);
  scene.stop();
}

TEST_F(PhSmoothNodeTest, ARotationGoesTheShortWay) {
  give(turned(170.0));
  scene.start();
  run(0.01);
  give(turned(-170.0));
  for (int i = 0; i < 100; ++i) {
    run(0.01);
    EXPECT_GE(std::abs(degreesOf(out())), 169.9) << "through 180, not 0";
    const auto q = out().getAs<PhQuaternionf>();
    ASSERT_TRUE(q);
    EXPECT_NEAR(std::hypot(q->z(), q->w()), 1.0, 1e-5);
  }
  EXPECT_NEAR(degreesOf(out()), -170.0, 0.1);
  scene.stop();
}

TEST_F(PhSmoothNodeTest, WhatIsNoPlaceToGoToIsNotGoneTo) {
  give(1.0);
  scene.start();
  run(0.01);
  give(std::numeric_limits<double>::quiet_NaN());
  run(0.1);
  EXPECT_DOUBLE_EQ(number(), 1.0);
  give(2.0);
  run(3.0);
  EXPECT_DOUBLE_EQ(number(), 2.0) << "nor does it spoil what comes after";

  give(PhVariant(std::string("ready")));
  run(0.01);
  EXPECT_EQ(out().toString(), "ready");
  give(PhVariant());
  run(0.01);
  EXPECT_FALSE(out().isValid());
  give(7.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 7.0) << "starts over";
  scene.stop();
}

// Spring

TEST_F(PhSpringNodeTest, GoesPastAndComesBack) {
  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  double most = 0.0;
  for (int i = 0; i < 100; ++i) {
    run(0.01);
    most = std::max(most, number());
  }
  // By how much a spring overshoots is known from its damping.
  EXPECT_NEAR(most,
              1.0 + std::exp(-3.14159265 * 0.4 / std::sqrt(1.0 - 0.4 * 0.4)),
              0.005);
  run(5.0);
  EXPECT_DOUBLE_EQ(number(), 1.0);
  EXPECT_FALSE(node->needsGraphTick());
  scene.stop();
}

TEST_F(PhSpringNodeTest, SwingsAsOftenAsItIsSetTo) {
  node->setFrequency(2.0);
  node->setDamping(0.0);
  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  run(0.25);
  EXPECT_NEAR(number(), 2.0, 1e-6) << "half a swing on";
  run(0.25);
  EXPECT_NEAR(number(), 0.0, 1e-6) << "a whole one";
  run(50.0);
  EXPECT_NEAR(number(), 0.0, 1e-4) << "a hundred later";
  EXPECT_TRUE(node->needsGraphTick());
  scene.stop();
}

TEST_F(PhSpringNodeTest, WithEnoughDampingItDoesNotOvershoot) {
  double atCritical = 0.0;
  for (const double damping : {1.0, 3.0}) {
    node->setDamping(damping);
    give(0.0);
    scene.start();
    run(0.01);
    give(1.0);
    double before = 0.0;
    for (int i = 0; i < 20; ++i) {
      run(0.01);
      EXPECT_GE(number(), before);
      EXPECT_LE(number(), 1.0);
      before = number();
    }
    if (damping == 1.0)
      atCritical = before;
    else
      EXPECT_LT(before, atCritical) << "more only slows it down";
    run(20.0);
    EXPECT_DOUBLE_EQ(number(), 1.0);
    scene.stop();
  }
}

TEST_F(PhSpringNodeTest, MovesTheSameAtAnyFrameRate) {
  for (const double damping : {0.2, 1.0, 2.0}) {
    node->setDamping(damping);
    std::vector<double> ends;
    for (const double step : {0.005, 0.01, 0.1, 0.4}) {
      give(0.0);
      scene.start();
      run(0.4, 0.4);
      give(1.0);
      run(0.4, step);
      ends.push_back(number());
      scene.stop();
    }
    for (const double end : ends)
      EXPECT_NEAR(end, ends.front(), 1e-9) << "damping " << damping;
  }
}

TEST_F(PhSpringNodeTest, AVeryLongFrameDoesNotBlowItUp) {
  for (const double damping : {0.2, 1.0, 50.0}) {
    node->setDamping(damping);
    node->setFrequency(30.0);
    give(0.0);
    scene.start();
    run(0.01);
    give(1.0);
    run(1000.0, 500.0);
    EXPECT_NEAR(number(), 1.0, 1e-6) << "damping " << damping;
    scene.stop();
  }
}

TEST_F(PhSpringNodeTest, MovesEachOfAVectorAndKeepsItsSpeed) {
  give(vector(0.0f, 0.0f, 0.0f));
  scene.start();
  run(0.01);
  give(vector(1.0f, -2.0f, 0.0f));
  run(0.1);
  const auto going = out().getAs<PhVector3f>();
  ASSERT_TRUE(going);
  EXPECT_NEAR(going->y(), -2.0f * going->x(), 1e-5f);
  EXPECT_FLOAT_EQ(going->z(), 0.0f);
  // Called back, it goes on for a moment first.
  give(vector(0.0f, 0.0f, 0.0f));
  run(0.01);
  EXPECT_GT(out().getAs<PhVector3f>()->x(), going->x());
  scene.stop();
}

// Rate

TEST_F(PhRateNodeTest, IsTheChangeInASecond) {
  scene.start();
  double x = 3.0;
  give(x);
  run(0.01);
  EXPECT_DOUBLE_EQ(number("rate"), 0.0);
  for (int i = 0; i < 30; ++i) {
    give(x -= 0.02);
    run(0.01);
    EXPECT_NEAR(number("rate"), -2.0, 1e-6) << "from the first step on";
    EXPECT_NEAR(number("speed"), 2.0, 1e-6);
  }
  run(0.05);
  EXPECT_NEAR(number("rate"), -1.0, 1e-6) << "half of the window is still";
  run(0.1);
  EXPECT_DOUBLE_EQ(number("rate"), 0.0);
  EXPECT_FALSE(node->needsGraphTick());
  scene.stop();
}

TEST_F(PhRateNodeTest, AValueThatComesEveryOtherFrameIsNoSpike) {
  scene.start();
  double x = 0.0;
  give(x);
  run(0.01);
  for (int i = 0; i < 40; ++i) {
    if (i % 2 == 0)
      give(x += 0.02); // 1 a second
    run(0.01);
    if (i > 20) {
      EXPECT_NEAR(number("rate"), 1.0, 0.21);
    }
  }
  scene.stop();
}

TEST_F(PhRateNodeTest, AfterARestItIsMeasuredFromTheStepBefore) {
  give(0.0);
  scene.start();
  run(10.0, 0.1);
  give(1.0);
  run(0.01);
  EXPECT_NEAR(number("rate"), 10.0, 1e-6) << "1 in a window of 0.1 s";
  scene.stop();
}

TEST_F(PhRateNodeTest, WithoutAWindowItIsFromTheFrameBefore) {
  node->setWindow(0.0);
  give(0.0);
  scene.start();
  run(0.05, 0.05);
  give(1.0);
  run(0.05, 0.05);
  EXPECT_NEAR(number("rate"), 20.0, 1e-6);
  run(0.05, 0.05);
  EXPECT_DOUBLE_EQ(number("rate"), 0.0);
  scene.stop();
}

TEST_F(PhRateNodeTest, OfAVectorTheSpeedIsItsLength) {
  give(vector(0.0f, 0.0f, 0.0f));
  scene.start();
  run(0.1, 0.1);
  give(vector(0.3f, -0.4f, 0.0f));
  run(0.1, 0.1);
  const auto rate = out("rate").getAs<PhVector3f>();
  ASSERT_TRUE(rate);
  EXPECT_NEAR(rate->x(), 3.0f, 1e-4f);
  EXPECT_NEAR(rate->y(), -4.0f, 1e-4f);
  EXPECT_NEAR(number("speed"), 5.0, 1e-4);
  scene.stop();
}

TEST_F(PhRateNodeTest, WhatHasNoRateGivesNone) {
  give(1.0);
  scene.start();
  run(0.01);
  give(PhVariant(std::string("ready")));
  run(0.01);
  EXPECT_FALSE(out("rate").isValid());
  EXPECT_DOUBLE_EQ(number("speed"), 0.0);
  give(100.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number("rate"), 0.0) << "it was not at 1 just now";
  give(std::numeric_limits<double>::infinity());
  run(0.01);
  EXPECT_DOUBLE_EQ(number("rate"), 0.0);
  scene.stop();
}

// Value Delay

TEST_F(PhValueDelayNodeTest, GivesWhatThereWasThen) {
  node->setDelay(0.1);
  give(0.0);
  scene.start();
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 0.0) << "the first comes at once";
  for (int i = 1; i <= 50; ++i) {
    give(static_cast<double>(i));
    run(0.01);
    EXPECT_DOUBLE_EQ(number(), std::max(0, i - 10));
  }
  run(0.1);
  EXPECT_DOUBLE_EQ(number(), 50.0);
  EXPECT_FALSE(node->needsGraphTick());
  scene.stop();
}

TEST_F(PhValueDelayNodeTest, TakesAnyValueAndNoValue) {
  node->setDelay(0.05);
  scene.start();
  run(0.05);
  give(PhVariant(std::string("one")));
  run(0.01);
  EXPECT_EQ(out().toString(), "one") << "the first there is, not the start";
  give(PhVariant());
  run(0.02);
  EXPECT_EQ(out().toString(), "one");
  give(vector(1.0f, 2.0f, 3.0f));
  run(0.04);
  EXPECT_FALSE(out().isValid());
  run(0.03);
  ASSERT_TRUE(out().getAs<PhVector3f>());
  scene.stop();
}

TEST_F(PhValueDelayNodeTest, AShorterDelayCatchesUp) {
  node->setDelay(10.0);
  give(0.0);
  scene.start();
  run(0.01);
  give(1.0);
  run(0.1);
  give(2.0);
  run(0.1);
  EXPECT_DOUBLE_EQ(number(), 0.0);
  node->setDelay(0.15);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 1.0);
  node->setDelay(0.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 2.0);
  give(3.0);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 3.0) << "no delay is none at all";
  scene.stop();
}

// Curve Map and Gradient Map

TEST_F(PhCurveMapNodeTest, FollowsWhatIsDrawn) {
  scene.start();
  const auto at = [&](double x) {
    node->findInput("x")->setValue(x);
    run(0.01);
    return number();
  };
  EXPECT_DOUBLE_EQ(at(0.25), 0.25) << "a straight line to begin with";
  EXPECT_DOUBLE_EQ(at(-1.0), 0.0);
  EXPECT_DOUBLE_EQ(at(2.0), 1.0);

  PhAnimationChannel curve;
  curve.setKeys({{0.0, 0.0, PhKeyInterp::Linear},
                 {0.5, 4.0, PhKeyInterp::Constant},
                 {1.0, -1.0}});
  node->findInput("x")->setValue(0.25);
  node->setCurve(curve);
  run(0.01);
  EXPECT_DOUBLE_EQ(number(), 2.0) << "a new curve counts at once";
  EXPECT_DOUBLE_EQ(at(0.75), 4.0);
  EXPECT_DOUBLE_EQ(at(1.0), -1.0);

  node->setCurve({});
  EXPECT_DOUBLE_EQ(at(0.6), 0.6) << "without keys";
  scene.stop();
}

TEST_F(PhCurveMapNodeTest, IsSavedWithTheGraph) {
  PhAnimationChannel curve;
  curve.setKeys({{0.0, 1.0, PhKeyInterp::Linear}, {1.0, 0.0}});
  node->setCurve(curve);
  auto *gradient = add<PhGradientMapNode>(scene);
  gradient->setGradient(PhGradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 1.0f)},
                                    {0.5f, PhColor(0.0f, 0.0f, 1.0f, 0.5f)}}));
  const std::string file = (root / "maps.scene").string();
  ASSERT_TRUE(scene.saveToFile(file));

  PhGraphScene read;
  ASSERT_TRUE(read.loadFromFile(file));
  const PhCurveMapNode *curveRead = nullptr;
  const PhGradientMapNode *gradientRead = nullptr;
  for (auto *each : read.graph().nodes()) {
    if (const auto *found = dynamic_cast<const PhCurveMapNode *>(each))
      curveRead = found;
    if (const auto *found = dynamic_cast<const PhGradientMapNode *>(each))
      gradientRead = found;
  }
  ASSERT_TRUE(curveRead);
  EXPECT_EQ(curveRead->curve().keyCount(), 2u);
  EXPECT_DOUBLE_EQ(curveRead->curve().evaluate(0.25), 0.75);
  ASSERT_TRUE(gradientRead);
  EXPECT_EQ(gradientRead->gradient(), gradient->gradient());
}

TEST_F(PhGradientMapNodeTest, GivesTheColourThere) {
  scene.start();
  const auto at = [&](double x) {
    node->findInput("x")->setValue(x);
    run(0.01);
    const auto color = out().getAs<PhColor>();
    return color ? *color : PhColor(-1.0f, -1.0f, -1.0f, -1.0f);
  };
  EXPECT_FLOAT_EQ(at(0.5).g, 0.5f) << "black to white to begin with";
  node->setGradient(PhGradient({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 1.0f)},
                                {1.0f, PhColor(0.0f, 0.0f, 1.0f, 0.0f)}}));
  const PhColor quarter = at(0.25);
  EXPECT_FLOAT_EQ(quarter.r, 0.75f);
  EXPECT_FLOAT_EQ(quarter.b, 0.25f);
  EXPECT_FLOAT_EQ(quarter.a, 0.75f);
  EXPECT_EQ(at(-3.0), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_EQ(at(3.0), PhColor(0.0f, 0.0f, 1.0f, 0.0f));
  scene.stop();
}
