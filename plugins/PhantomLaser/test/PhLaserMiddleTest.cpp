#include "PhLaserMiddle.hpp"

#include <codec/vector/PhSvg.hpp>
#include <core/PhVectorPicture.hpp>
#include <render/PhDrawing.hpp>
#include "PhLaserLines.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Shapes as few lines: their middle where they are lines themselves.
namespace {

using PhOutlines::Outline;

float lengthOf(const PhLaserWay &way) {
  float length = 0.0f;
  for (size_t i = 1; i < way.points.size(); ++i)
    length += PhVector2f(way.points[i] - way.points[i - 1]).norm();
  if (way.closed)
    length += PhVector2f(way.points.front() - way.points.back()).norm();
  return length;
}

// How far a place is from the nearest of the ways.
float awayFrom(const std::vector<PhLaserWay> &ways, const PhVector2f &p) {
  float nearest = std::numeric_limits<float>::max();
  for (const PhLaserWay &way : ways)
    for (size_t i = way.closed ? 0 : 1; i < way.points.size(); ++i) {
      const PhVector2f a =
          way.points[(i + way.points.size() - 1) % way.points.size()];
      const PhVector2f along(way.points[i] - a), there(p - a);
      const float t = std::clamp(
          there.dot(along) / std::max(along.squaredNorm(), 1e-12f), 0.0f, 1.0f);
      nearest = std::min(nearest, PhVector2f(there - along * t).norm());
    }
  return nearest;
}

Outline round(float x, float y, float radius, bool back = false) {
  Outline outline;
  for (int i = 0; i < 64; ++i) {
    const float at =
        static_cast<float>(back ? -i : i) * std::numbers::pi_v<float> / 32.0f;
    outline.push_back({x + radius * std::cos(at), y + radius * std::sin(at)});
  }
  return outline;
}
Outline rect(float left, float top, float right, float bottom) {
  return {{left, top}, {right, top}, {right, bottom}, {left, bottom}};
}

PhVectorPicture read(const std::string &inner) {
  const auto read = PhSvg::read("<svg xmlns='http://www.w3.org/2000/svg' "
                                "viewBox='0 0 100 100'>" +
                                inner + "</svg>");
  return read.document ? read.document->picture() : PhVectorPicture();
}

} // namespace

TEST(PhLaserMiddle, ABarIsOneLineFromEndToEnd) {
  // Whichever way round it goes, and wherever and however large it is.
  Outline bar = rect(1000.0f, 20.0f, 1100.0f, 30.0f);
  for (int i = 0; i < 2; ++i) {
    const auto ways = phLaserMiddle({&bar, 1});
    ASSERT_EQ(ways.size(), 1u);
    EXPECT_FALSE(ways[0].closed);
    ASSERT_EQ(ways[0].points.size(), 2u);
    EXPECT_NEAR(ways[0].points[0].y(), 25.0f, 0.05f);
    EXPECT_NEAR(ways[0].points[1].y(), 25.0f, 0.05f);
    EXPECT_NEAR(lengthOf(ways[0]), 100.0f, 0.1f);
    std::ranges::reverse(bar);
  }
  for (PhVector2f &p : bar)
    p *= 1e-4f;
  const auto small = phLaserMiddle({&bar, 1});
  ASSERT_EQ(small.size(), 1u);
  EXPECT_NEAR(lengthOf(small[0]), 0.01f, 1e-4f);
}

TEST(PhLaserMiddle, ACornerIsWhereTheMiddlesMeet) {
  const Outline corner = {{0.0f, 0.0f},   {10.0f, 0.0f},   {10.0f, 90.0f},
                          {80.0f, 90.0f}, {80.0f, 100.0f}, {0.0f, 100.0f}};
  const auto ways = phLaserMiddle({&corner, 1});
  ASSERT_EQ(ways.size(), 1u);
  EXPECT_NEAR(lengthOf(ways[0]), 95.0f + 75.0f, 1.0f);
  for (const PhVector2f &p : {PhVector2f(5.0f, 0.0f), PhVector2f(5.0f, 95.0f),
                              PhVector2f(80.0f, 95.0f)})
    EXPECT_LT(awayFrom(ways, p), 0.5f) << p.x() << " " << p.y();
}

TEST(PhLaserMiddle, WhereLinesMeetTheStraightOneGoesOn) {
  const Outline tee = {{0.0f, 0.0f},   {100.0f, 0.0f}, {100.0f, 10.0f},
                       {55.0f, 10.0f}, {55.0f, 80.0f}, {45.0f, 80.0f},
                       {45.0f, 10.0f}, {0.0f, 10.0f}};
  const auto ways = phLaserMiddle({&tee, 1});
  ASSERT_EQ(ways.size(), 2u);
  const PhLaserWay &bar =
      lengthOf(ways[0]) > lengthOf(ways[1]) ? ways[0] : ways[1];
  const PhLaserWay &stem =
      lengthOf(ways[0]) > lengthOf(ways[1]) ? ways[1] : ways[0];
  EXPECT_NEAR(lengthOf(bar), 100.0f, 0.5f);
  // It does not give way to the stem.
  for (const PhVector2f &p : bar.points)
    EXPECT_NEAR(p.y(), 5.0f, 0.3f);
  EXPECT_NEAR(lengthOf(stem), 75.0f, 0.5f);
  for (const PhVector2f &p : stem.points)
    EXPECT_NEAR(p.x(), 50.0f, 0.3f);
}

TEST(PhLaserMiddle, ACrossIsTwoLines) {
  const std::vector<Outline> both = {rect(0.0f, 45.0f, 100.0f, 55.0f),
                                     rect(45.0f, 0.0f, 55.0f, 100.0f)};
  const auto ways = phLaserMiddle(PhOutlines::enclosed(both));
  ASSERT_EQ(ways.size(), 2u);
  EXPECT_NEAR(lengthOf(ways[0]), 100.0f, 0.5f);
  EXPECT_NEAR(lengthOf(ways[1]), 100.0f, 0.5f);
  EXPECT_LT(awayFrom({ways[0]}, {50.0f, 50.0f}), 0.3f);
  EXPECT_LT(awayFrom({ways[1]}, {50.0f, 50.0f}), 0.3f);
}

TEST(PhLaserMiddle, ShortEndsAreKeptAndCornersAreNot) {
  // A foot that stands out by as much as it is wide.
  const Outline foot = {{0.0f, 0.0f},   {100.0f, 0.0f}, {100.0f, 10.0f},
                        {60.0f, 10.0f}, {60.0f, 20.0f}, {50.0f, 20.0f},
                        {50.0f, 10.0f}, {0.0f, 10.0f}};
  EXPECT_LT(awayFrom(phLaserMiddle({&foot, 1}), {55.0f, 20.0f}), 0.5f);
  // Cut off askew, it still ends in the middle of the cut.
  const Outline askew = {
      {0.0f, 0.0f}, {100.0f, 0.0f}, {90.0f, 10.0f}, {0.0f, 10.0f}};
  const auto ways = phLaserMiddle({&askew, 1});
  ASSERT_EQ(ways.size(), 1u);
  EXPECT_LT(awayFrom(ways, {95.0f, 5.0f}), 0.5f);
  for (const PhVector2f &p : ways[0].points)
    EXPECT_NEAR(p.y(), 5.0f, 0.5f);
}

TEST(PhLaserMiddle, ARingIsOneLineRound) {
  const std::vector<Outline> ring = {round(0.0f, 0.0f, 50.0f),
                                     round(0.0f, 0.0f, 40.0f, true)};
  const auto ways = phLaserMiddle(ring);
  ASSERT_EQ(ways.size(), 1u);
  EXPECT_TRUE(ways[0].closed);
  for (const PhVector2f &p : ways[0].points)
    EXPECT_NEAR(p.norm(), 45.0f, 0.5f);
  EXPECT_NEAR(lengthOf(ways[0]), 90.0f * std::numbers::pi_v<float>, 3.0f);
}

TEST(PhLaserMiddle, WhatIsNoLineIsDrawnAround) {
  Outline star;
  for (int i = 0; i < 10; ++i) {
    const float at = static_cast<float>(i) * std::numbers::pi_v<float> / 5.0f;
    const float far = i % 2 == 0 ? 50.0f : 19.0f;
    star.push_back({far * std::sin(at), -far * std::cos(at)});
  }
  for (const Outline &shape :
       {round(0.0f, 0.0f, 30.0f), rect(0.0f, 0.0f, 30.0f, 25.0f), star,
        Outline{{0.0f, 0.0f}, {50.0f, 0.0f}, {25.0f, 40.0f}}}) {
    const auto ways = phLaserMiddle({&shape, 1});
    ASSERT_EQ(ways.size(), 1u);
    EXPECT_TRUE(ways[0].closed);
    EXPECT_EQ(ways[0].points, shape);
  }
}

TEST(PhLaserMiddle, EachPartIsWhatItIs) {
  // A line, and a disc with a small hole, which stays.
  const std::vector<Outline> parts = {rect(0.0f, 0.0f, 100.0f, 10.0f),
                                      round(50.0f, 60.0f, 30.0f),
                                      round(50.0f, 60.0f, 5.0f, true)};
  const auto ways = phLaserMiddle(parts);
  ASSERT_EQ(ways.size(), 3u);
  EXPECT_EQ(std::ranges::count_if(
                ways, [](const PhLaserWay &way) { return way.closed; }),
            2);
}

TEST(PhLaserMiddle, NothingComesOfNothing) {
  EXPECT_TRUE(phLaserMiddle({}).empty());
  const Outline flat = {{0.0f, 0.0f}, {10.0f, 0.0f}, {20.0f, 0.0f}};
  for (const PhLaserWay &way : phLaserMiddle({&flat, 1}))
    for (const PhVector2f &p : way.points)
      EXPECT_TRUE(std::isfinite(p.x()) && std::isfinite(p.y()));
}

TEST(PhLaserMiddle, TheLinesOfAnSvgAreAsTheyWereDrawn) {
  const auto picture =
      read("<path d='M10 50H90' stroke='red' stroke-width='20'/>"
           "<rect x='20' y='5' width='60' height='20' fill='blue' "
           "stroke='lime' stroke-width='4'/>"
           "<rect x='20' y='75' width='60' height='20' fill='blue' "
           "stroke='black'/>");
  EXPECT_EQ(phLaserLinesOf(picture).size(), 5u); // around all of them
  const auto lines = phLaserLinesOf(picture, true);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_FALSE(lines[0].closed);
  ASSERT_EQ(lines[0].points.size(), 2u);
  EXPECT_NEAR(lines[0].points[0].x(), -0.8f, 1e-4f);
  EXPECT_NEAR(lines[0].points[0].y(), 0.0f, 1e-4f);
  EXPECT_NEAR(lines[0].points[1].x(), 0.8f, 1e-4f);
  // Filled, with a line around it, is that line.
  EXPECT_TRUE(lines[1].closed);
  EXPECT_EQ(lines[1].points.size(), 4u);
  EXPECT_FLOAT_EQ(lines[1].colorAt(0).g, 1.0f);
  EXPECT_FLOAT_EQ(lines[1].colorAt(0).b, 0.0f);
  // But not where that one gives no light.
  EXPECT_FLOAT_EQ(lines[2].colorAt(0).b, 1.0f);
}
