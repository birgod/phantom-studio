#include <math/PhPolyline.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

using PhPolyline::Points;

const Points kSquare = {{0, 0}, {40, 0}, {40, 40}, {0, 40}};

float distance(const PhVector2f &a, const PhVector2f &b) {
  return std::hypot(a.x() - b.x(), a.y() - b.y());
}
float distanceToLine(const PhVector2f &p, const Points &line, bool closed) {
  float least = std::numeric_limits<float>::max();
  for (size_t i = closed ? 0 : 1; i < line.size(); ++i) {
    const PhVector2f &a = line[i > 0 ? i - 1 : line.size() - 1], &b = line[i];
    const float x = b.x() - a.x(), y = b.y() - a.y();
    const float at = std::clamp(((p.x() - a.x()) * x + (p.y() - a.y()) * y) /
                                    (x * x + y * y),
                                0.0f, 1.0f);
    least = std::min(least, distance(p, {a.x() + x * at, a.y() + y * at}));
  }
  return least;
}
Points ring(int count, float radius, float roughness = 0.0f) {
  Points points;
  for (int i = 0; i < count; ++i) {
    const float angle = static_cast<float>(i) * 2.0f *
                        std::numbers::pi_v<float> / static_cast<float>(count);
    const float r = radius + (i % 2 ? roughness : -roughness);
    points.push_back(
        {100.0f + r * std::cos(angle), 100.0f + r * std::sin(angle)});
  }
  return points;
}

} // namespace

TEST(PhPolyline, ALengthGoesRoundWhenItIsClosed) {
  EXPECT_DOUBLE_EQ(PhPolyline::length(kSquare, false), 120.0);
  EXPECT_DOUBLE_EQ(PhPolyline::length(kSquare, true), 160.0);
  EXPECT_DOUBLE_EQ(PhPolyline::length({}, true), 0.0);
  EXPECT_DOUBLE_EQ(PhPolyline::length({{3, 4}}, true), 0.0);
}

TEST(PhPolyline, PointsAreTheSameWayApart) {
  // However unevenly it had them.
  const Points line = {{0, 0}, {1, 0}, {2, 0}, {2, 0}, {30, 0}, {30, 30}};
  const Points open = PhPolyline::resampled(line, false, 7);
  ASSERT_EQ(open.size(), 7u);
  EXPECT_EQ(open.front(), line.front());
  EXPECT_EQ(open.back(), line.back());
  for (size_t i = 1; i < open.size(); ++i)
    EXPECT_NEAR(distance(open[i - 1], open[i]), 10.0f, 1e-4f);

  const Points closed = PhPolyline::resampled(kSquare, true, 16);
  ASSERT_EQ(closed.size(), 16u) << "the first is not there twice";
  for (size_t i = 0; i < closed.size(); ++i)
    EXPECT_NEAR(distance(closed[i], closed[(i + 1) % 16]), 10.0f, 1e-4f);

  EXPECT_EQ(PhPolyline::countFor(kSquare, true, 10.0f), 16u);
  EXPECT_EQ(PhPolyline::countFor(kSquare, false, 10.0f), 13u);
  EXPECT_EQ(PhPolyline::countFor(kSquare, false, 11.0f), 12u) << "about";
  // Neither fewer than there have to be nor more than there may.
  EXPECT_EQ(PhPolyline::countFor(kSquare, false, 1000.0f), 2u);
  EXPECT_EQ(PhPolyline::countFor(kSquare, true, 1000.0f), 3u);
  EXPECT_EQ(PhPolyline::countFor(kSquare, false, 1e-30f),
            PhPolyline::MostPoints);
  EXPECT_EQ(
      PhPolyline::resampled(kSquare, true, PhPolyline::MostPoints * 2).size(),
      PhPolyline::MostPoints);

  // As many as were asked for of a line that goes nowhere too.
  EXPECT_EQ(PhPolyline::resampled({{5, 5}}, false, 3), Points(3, {5, 5}));
  EXPECT_EQ(PhPolyline::resampled({{5, 5}, {5, 5}}, true, 3),
            Points(3, {5, 5}));
  EXPECT_TRUE(PhPolyline::resampled({}, true, 3).empty());
  EXPECT_EQ(PhPolyline::countFor({}, true, 3.0f), 0u);
}

TEST(PhPolyline, SmoothingRoundsCornersAndTakesNoiseAway) {
  // A corner is cut half way between it and the middle of the two ends of what
  // it is the average of, however few points there are.
  const Points corner =
      PhPolyline::smoothed({{0, 0}, {50, 0}, {50, 50}}, false, 10.0f);
  EXPECT_EQ(corner.front(), PhVector2f(0, 0)) << "the ends stay";
  EXPECT_EQ(corner.back(), PhVector2f(50, 50));
  const auto nearest = [](const Points &points, const PhVector2f &to) {
    float least = std::numeric_limits<float>::max();
    for (const PhVector2f &point : points)
      least = std::min(least, distance(point, to));
    return least;
  };
  EXPECT_NEAR(nearest(corner, {50, 0}), std::hypot(2.5f, 2.5f), 1e-3f);
  EXPECT_LT(nearest(corner, {25, 0}), 2.0f) << "straight where it was";

  // The same all around, over the first point too.
  const Points square = PhPolyline::smoothed(kSquare, true, 10.0f);
  for (const PhVector2f &at : kSquare)
    EXPECT_NEAR(nearest(square, at), std::hypot(2.5f, 2.5f), 1e-3f);
  for (const PhVector2f &point : square) {
    EXPECT_GE(point.x(), -1e-4f);
    EXPECT_LE(point.x(), 40.0f + 1e-4f);
  }

  const Points rough = ring(360, 50.0f, 1.0f);
  for (const PhVector2f &point : PhPolyline::smoothed(rough, true, 15.0f))
    EXPECT_NEAR(distance(point, {100, 100}), 50.0f, 0.8f);

  // Far from the middle it is as exact.
  Points far = kSquare;
  for (PhVector2f &point : far)
    point = {point.x() + 100000.0f, point.y() + 100000.0f};
  EXPECT_NEAR(
      nearest(PhPolyline::smoothed(far, true, 10.0f), {100000.0f, 100000.0f}),
      std::hypot(2.5f, 2.5f), 0.02f);

  // More than all of it: the middle.
  for (const PhVector2f &point : PhPolyline::smoothed(
           kSquare, true, std::numeric_limits<float>::infinity()))
    EXPECT_LT(distance(point, {20, 20}), 1e-3f);
  EXPECT_EQ(PhPolyline::smoothed(kSquare, true, 0.0f), kSquare);
  EXPECT_EQ(PhPolyline::smoothed(kSquare, true,
                                 std::numeric_limits<float>::quiet_NaN()),
            kSquare);
  const Points same(4, {7, 7});
  EXPECT_EQ(PhPolyline::smoothed(same, true, 5.0f), same);
  EXPECT_LE(PhPolyline::smoothed(kSquare, true, 1e-5f).size(),
            PhPolyline::MostPoints + 4);
}

TEST(PhPolyline, LeavesOutWhatTheLineDoesWithout) {
  // A square of many points, beginning in the middle of a side.
  Points dense = PhPolyline::resampled(kSquare, true, 160);
  std::ranges::rotate(dense, dense.begin() + 13);
  Points corners = PhPolyline::simplified(dense, true, 0.5f);
  ASSERT_EQ(corners.size(), 4u) << "where it begins is no corner";
  EXPECT_NEAR(PhPolyline::length(corners, true), 160.0, 1e-3);

  // Nothing is further from what is left than was said.
  const Points rough = ring(400, 60.0f, 0.3f);
  for (const bool closed : {true, false}) {
    const Points few = PhPolyline::simplified(rough, closed, 1.0f);
    EXPECT_LT(few.size(), 60u);
    for (const PhVector2f &point : rough)
      EXPECT_LE(distanceToLine(point, few, closed), 1.0001f);
  }
  const Points open = PhPolyline::simplified(rough, false, 1.0f);
  EXPECT_EQ(open.front(), rough.front());
  EXPECT_EQ(open.back(), rough.back());

  // There and back again: the end is not lost, though it is on no way across.
  EXPECT_EQ(
      PhPolyline::simplified({{0, 0}, {50, 0}, {10, 0}}, false, 1.0f).size(),
      3u);
  EXPECT_EQ(PhPolyline::simplified(kSquare, true, 0.0f), kSquare);
  EXPECT_EQ(PhPolyline::simplified(Points(5, {1, 1}), true, 1.0f).size(), 1u);
}

TEST(PhPolyline, TellsWhereItGoes) {
  const std::vector<float> open = PhPolyline::turns(kSquare, false);
  ASSERT_EQ(open.size(), 4u);
  EXPECT_NEAR(open[0], 0.0f, 1e-3f);
  EXPECT_NEAR(open[1], 45.0f, 1e-3f) << "clockwise, y being down";
  EXPECT_NEAR(open[2], 135.0f, 1e-3f);
  EXPECT_NEAR(std::abs(open[3]), 180.0f, 1e-3f);
  EXPECT_NEAR(PhPolyline::turns(kSquare, true)[0], -45.0f, 1e-3f);

  // Places that are there twice go the way of the line, not to the right.
  for (const bool closed : {false, true})
    for (const float turn : PhPolyline::turns(
             {{0, 0}, {0, 0}, {0, 9}, {0, 9}, {0, 20}, {0, 20}}, closed))
      EXPECT_NEAR(std::abs(turn), 90.0f, 1e-3f);
  EXPECT_EQ(PhPolyline::turns({{1, 1}}, false), std::vector<float>{0.0f});
  EXPECT_EQ(PhPolyline::turns({{1, 1}}, true), std::vector<float>{0.0f});
  EXPECT_TRUE(PhPolyline::turns({}, true).empty());
}
