#include <math/PhSpline.hpp>

#include <gtest/gtest.h>

namespace {
PhSpline2f makeSpline(PhSplineInterpolation interp) {
  PhSpline2f s;
  s.setInterpolation(interp);
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 2.0f));
  s.addPoint(PhVector2f(2.0f, -1.0f));
  s.addPoint(PhVector2f(3.0f, 0.0f));
  return s;
}

void expectVecNear(const PhVector2f &a, const PhVector2f &b,
                   float eps = 1e-4f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}
} // namespace

TEST(PhSplineTest, SegmentCount) {
  EXPECT_EQ(makeSpline(PhSplineInterpolation::Linear).segmentCount(), 3);
  PhSpline2f closed = makeSpline(PhSplineInterpolation::Linear);
  closed.setClosed(true);
  EXPECT_EQ(closed.segmentCount(), 4);
}

// Every interpolating method must pass through its control points at the
// segment endpoints.
TEST(PhSplineTest, PassesThroughKnots) {
  for (auto interp :
       {PhSplineInterpolation::Linear, PhSplineInterpolation::Bezier,
        PhSplineInterpolation::CatmullRom}) {
    PhSpline2f s = makeSpline(interp);
    for (int seg = 0; seg < s.segmentCount(); ++seg) {
      expectVecNear(s.evaluateSegment(seg, 0.0f), s.knots()[seg].position);
      expectVecNear(s.evaluateSegment(seg, 1.0f), s.knots()[seg + 1].position);
    }
  }
}

TEST(PhSplineTest, LinearMidpoint) {
  PhSpline2f s = makeSpline(PhSplineInterpolation::Linear);
  expectVecNear(s.evaluateSegment(0, 0.5f), PhVector2f(0.5f, 1.0f));
}

TEST(PhSplineTest, SampleCount) {
  PhSpline2f s = makeSpline(PhSplineInterpolation::CatmullRom);
  EXPECT_EQ(s.sample(8).size(), static_cast<size_t>(3 * 8 + 1));
}

// Switching Catmull-Rom -> Bezier bakes the tangents into handles, so the
// evaluated curve must be unchanged.
TEST(PhSplineTest, InterpolationSwitchPreservesShape) {
  PhSpline2f catmull = makeSpline(PhSplineInterpolation::CatmullRom);
  PhSpline2f bezier = catmull;
  bezier.setInterpolation(PhSplineInterpolation::Bezier);
  for (int i = 0; i <= 30; ++i) {
    const float t = static_cast<float>(i) / 30.0f;
    expectVecNear(catmull.evaluate(t), bezier.evaluate(t), 1e-3f);
  }
}

// Monotone cubic must not overshoot: on monotonically increasing data the
// interpolated curve stays monotone (no wiggle), unlike Catmull-Rom.
TEST(PhSplineTest, MonotoneNoOvershoot) {
  PhSpline2f s;
  s.setInterpolation(PhSplineInterpolation::Monotone);
  // y increases monotonically but with a sharp step that makes Catmull-Rom
  // overshoot below the previous value.
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 0.0f));
  s.addPoint(PhVector2f(2.0f, 1.0f));
  s.addPoint(PhVector2f(3.0f, 1.0f));

  float prevY = -1.0f;
  for (int i = 0; i <= 200; ++i) {
    const float y = s.evaluate(static_cast<float>(i) / 200.0f).y();
    EXPECT_GE(y, prevY - 1e-4f); // non-decreasing
    EXPECT_LE(y, 1.0f + 1e-4f);  // never exceeds the data range
    EXPECT_GE(y, -1e-4f);
    prevY = y;
  }
}

TEST(PhSplineTest, MonotonePassesThroughKnots) {
  PhSpline2f s;
  s.setInterpolation(PhSplineInterpolation::Monotone);
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 2.0f));
  s.addPoint(PhVector2f(2.0f, 3.0f));
  for (int seg = 0; seg < s.segmentCount(); ++seg) {
    expectVecNear(s.evaluateSegment(seg, 0.0f), s.knots()[seg].position);
    expectVecNear(s.evaluateSegment(seg, 1.0f), s.knots()[seg + 1].position);
  }
}

TEST(PhSplineTest, ClosedMonotoneJoinsPeriodicallyWithoutOvershoot) {
  PhSpline2f s;
  s.setInterpolation(PhSplineInterpolation::Monotone);
  s.setClosed(true);
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 2.0f));
  s.addPoint(PhVector2f(3.0f, 1.0f));

  const int closingSegment = s.segmentCount() - 1;
  expectVecNear(s.tangentSegment(closingSegment, 1.0f),
                s.tangentSegment(0, 0.0f));

  for (int segment = 0; segment < s.segmentCount(); ++segment) {
    const PhVector2f &a = s.knots()[segment].position;
    const PhVector2f &b = s.knots()[(segment + 1) % s.knotCount()].position;
    for (int i = 0; i <= 100; ++i) {
      const PhVector2f p =
          s.evaluateSegment(segment, static_cast<float>(i) / 100.0f);
      EXPECT_GE(p.x(), std::min(a.x(), b.x()) - 1e-4f);
      EXPECT_LE(p.x(), std::max(a.x(), b.x()) + 1e-4f);
      EXPECT_GE(p.y(), std::min(a.y(), b.y()) - 1e-4f);
      EXPECT_LE(p.y(), std::max(a.y(), b.y()) + 1e-4f);
    }
  }
}

TEST(PhSplineTest, EmptyAndSingle) {
  PhSpline2f empty;
  EXPECT_EQ(empty.segmentCount(), 0);
  EXPECT_TRUE(empty.sample(4).empty());

  PhSpline2f single;
  single.addPoint(PhVector2f(5.0f, 7.0f));
  EXPECT_EQ(single.segmentCount(), 0);
  expectVecNear(single.evaluate(0.5f), PhVector2f(5.0f, 7.0f));
}
