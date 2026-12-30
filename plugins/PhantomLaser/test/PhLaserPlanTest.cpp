#include "PhLaserPlan.hpp"

#include <core/PhVectorPicture.hpp>
#include <font/PhFontChoice.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhFontFallback.hpp>
#include <render/PhDrawing.hpp>
#include "PhLaserLines.hpp"
#include "PhLaserMirrors.hpp"
#include "PhLaserSafety.hpp"
#include "PhLaserStream.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include <gtest/gtest.h>

namespace {

const PhColor kWhite(1.0f, 1.0f, 1.0f, 1.0f);
const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
constexpr size_t kPlenty = 100000;

PhLaserLine line(std::vector<PhVector2f> points, bool closed = false,
                 PhColor color = kWhite) {
  return {std::move(points), {color}, closed};
}

float between(const PhLaserPoint &a, const PhLaserPoint &b) {
  return std::hypot(b.x - a.x, b.y - a.y);
}

// How far the beam goes with light, and without.
struct Ways {
  float lit = 0.0f, dark = 0.0f;
  float longestLit = 0.0f, longestDark = 0.0f;
};
Ways waysOf(const std::vector<PhLaserPoint> &points) {
  Ways ways;
  for (size_t i = 1; i < points.size(); ++i) {
    const float way = between(points[i - 1], points[i]);
    if (points[i].isLit()) {
      ways.lit += way;
      ways.longestLit = std::max(ways.longestLit, way);
    } else {
      ways.dark += way;
      ways.longestDark = std::max(ways.longestDark, way);
    }
  }
  return ways;
}

std::vector<PhLaserPoint> taken(PhLaserStream &stream, size_t count) {
  std::vector<PhLaserPoint> points;
  stream.take(count, points);
  return points;
}

// ── Lines ──────────────────────────────────────────────────────────────────

TEST(PhLaserLines, ADrawingsLongerSideIsAllOfTheSquareAndYGoesUp) {
  PhDrawing drawing;
  drawing.line({{0.0f, 0.0f}, {200.0f, 100.0f}}, 3.0f, kRed);
  const auto lines = phLaserLinesOf(drawing, {200.0f, 100.0f}, {});
  ASSERT_EQ(lines.size(), 1u);
  ASSERT_EQ(lines[0].points.size(), 2u);
  EXPECT_FALSE(lines[0].closed);
  EXPECT_FLOAT_EQ(lines[0].points[0].x(), -1.0f);
  EXPECT_FLOAT_EQ(lines[0].points[0].y(), 0.5f);
  EXPECT_FLOAT_EQ(lines[0].points[1].x(), 1.0f);
  EXPECT_FLOAT_EQ(lines[0].points[1].y(), -0.5f);
  EXPECT_EQ(lines[0].colorAt(1), kRed);
}

TEST(PhLaserLines, WhatIsFilledIsTheLineAroundIt) {
  PhDrawing drawing;
  drawing.rect({50.0f, 50.0f}, {20.0f, 10.0f}, kWhite);
  drawing.ellipse({50.0f, 50.0f}, {50.0f, 50.0f}, kWhite);
  drawing.ellipse({50.0f, 50.0f}, {50.0f, 50.0f}, kWhite, 1.0f, 0.0f, 0.0f,
                  90.0f);
  const auto lines = phLaserLinesOf(drawing, {100.0f, 100.0f}, {});
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_TRUE(lines[0].closed);
  EXPECT_EQ(lines[0].points.size(), 4u);
  EXPECT_TRUE(lines[1].closed);
  for (const PhVector2f &p : lines[1].points)
    EXPECT_NEAR(std::hypot(p.x(), p.y()), 0.5f, 1e-4f);
  // The straight pieces are never further off than one would see.
  const auto &round = lines[1].points;
  for (size_t i = 0; i < round.size(); ++i) {
    const PhVector2f &a = round[i], &b = round[(i + 1) % round.size()];
    EXPECT_GT(std::hypot((a.x() + b.x()) / 2, (a.y() + b.y()) / 2), 0.4985f);
  }
  // A quarter is open, from the right to the bottom.
  EXPECT_FALSE(lines[2].closed);
  EXPECT_NEAR(lines[2].points.front().x(), 0.5f, 1e-4f);
  EXPECT_NEAR(lines[2].points.back().y(), -0.5f, 1e-4f);
}

TEST(PhLaserLines, OpacityIsLightAndWhatHasNoneIsNotThere) {
  PhDrawing drawing;
  drawing.line({{0.0f, 0.0f}, {10.0f, 0.0f}}, 1.0f, {1.0f, 0.5f, 0.0f, 0.5f});
  drawing.line({{0.0f, 5.0f}, {10.0f, 5.0f}}, 1.0f, {0.0f, 0.0f, 0.0f, 1.0f});
  const auto lines = phLaserLinesOf(drawing, {10.0f, 10.0f}, {});
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_FLOAT_EQ(lines[0].colorAt(0).r, 0.5f);
  EXPECT_FLOAT_EQ(lines[0].colorAt(0).g, 0.25f);
}

TEST(PhLaserLines, AnSvgIsTheOutlinesOfItsShapes) {
  PhVectorPicture picture;
  picture.size = {40.0f, 20.0f};
  PhVectorPicture::Shape shape;
  shape.outlines = {{{0.0f, 0.0f}, {40.0f, 0.0f}, {40.0f, 20.0f}}};
  shape.paint.color = kRed;
  picture.shapes.push_back(shape);
  const auto lines = phLaserLinesOf(picture);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_TRUE(lines[0].closed);
  EXPECT_FLOAT_EQ(lines[0].points[2].x(), 1.0f);
  EXPECT_FLOAT_EQ(lines[0].points[2].y(), -0.5f);
}

// One the machine has; nothing where it has none.
PhFontChoice aFont() {
  for (const char *root : {"/usr/share/fonts", "/System/Library/Fonts",
                           "/Library/Fonts", "C:/Windows/Fonts"}) {
    std::error_code none;
    for (const auto &file :
         std::filesystem::recursive_directory_iterator(root, none))
      if (file.path().filename() == "DejaVuSans.ttf" ||
          file.path().filename() == "Arial.ttf" ||
          file.path().filename() == "arial.ttf") {
        const auto face = std::make_shared<PhFontFace>();
        if (face->open(file.path().string()))
          return {face};
      }
  }
  return {};
}

// They take as much of the square as the drawing does.
void expectAsShown(const PhLaserLines &lines, PhDrawing &drawing,
                   const PhFontChoice &font) {
  PhDrawingShape shown;
  shown.setFrame({{100.0f, 100.0f}, {100.0f, 100.0f}, false});
  shown.add(*drawing.parts().front(), font);
  PhVector2f least{9.0f, 9.0f}, most{-9.0f, -9.0f};
  PhVector2f leastShown = least, mostShown = most;
  const auto grow = [](PhVector2f &low, PhVector2f &high, float x, float y) {
    low = {std::min(low.x(), x), std::min(low.y(), y)};
    high = {std::max(high.x(), x), std::max(high.y(), y)};
  };
  for (const PhLaserLine &one : lines) {
    EXPECT_TRUE(one.closed);
    for (const PhVector2f &p : one.points)
      grow(least, most, p.x(), p.y());
  }
  const auto &corners = shown.shape().vertices; // x, y and a colour each
  ASSERT_FALSE(corners.empty());
  for (size_t i = 0; i < corners.size(); i += 6)
    grow(leastShown, mostShown, corners[i] * 2.0f - 1.0f,
         corners[i + 1] * 2.0f - 1.0f);
  EXPECT_NEAR(least.x(), leastShown.x(), 1e-3f);
  EXPECT_NEAR(least.y(), leastShown.y(), 1e-3f);
  EXPECT_NEAR(most.x(), mostShown.x(), 1e-3f);
  EXPECT_NEAR(most.y(), mostShown.y(), 1e-3f);
}

TEST(PhLaserLines, LettersAreWhereADrawingShowsThem) {
  const PhFontChoice font = aFont();
  if (!font.isReady())
    GTEST_SKIP() << "no font on this machine";
  PhDrawing drawing;
  drawing.text("Beam\n8", {60.0f, 40.0f}, 20.0f, kWhite, PhTextAlign::Center,
               30.0f);
  const auto lines = phLaserLinesOf(drawing, {100.0f, 100.0f}, font);
  // B 3, e 2, a 2, m 1 and 8 3.
  EXPECT_EQ(lines.size(), 11u);
  expectAsShown(lines, drawing, font);
}

TEST(PhLaserLines, LettersOfAnotherFontAreWhereADrawingShowsThem) {
  PhFontChoice font = aFont();
  font.fallback = phUsualFace();
  if (!font.isReady() || font.face->hasGlyph(U'あ') ||
      !font.fallback->hasGlyph(U'あ'))
    GTEST_SKIP() << "none of the fonts this goes by on this computer";
  font.fallbackSize = 2.0f;
  font.fallbackOffset = -0.3f;
  PhDrawing drawing;
  drawing.text("Aあ", {50.0f, 50.0f}, 20.0f, kWhite, PhTextAlign::Center);
  const auto lines = phLaserLinesOf(drawing, {100.0f, 100.0f}, font);
  EXPECT_FALSE(lines.empty());
  expectAsShown(lines, drawing, font);
}

TEST(PhLaserLines, LettersAlongTheirMiddleTakeHalfAsLong) {
  const PhFontChoice font = aFont();
  if (!font.isReady())
    GTEST_SKIP() << "no font on this machine";
  PhDrawing drawing;
  drawing.text("HTLO", {50.0f, 50.0f}, 20.0f, kWhite, PhTextAlign::Center);
  PhLaserLetters middles;
  const auto around = phLaserLinesOf(drawing, {100.0f, 100.0f}, font);
  const auto lines = phLaserLinesOf(drawing, {100.0f, 100.0f}, font, &middles);
  EXPECT_EQ(middles.size(), 4u);
  EXPECT_EQ(lines.size(), 7u); // H 3, T 2, L 1 and O 1
  const auto measure = [](const PhLaserLines &all) {
    float length = 0.0f, least = 9.0f, most = -9.0f;
    for (const PhLaserLine &one : all)
      for (size_t i = 0; i < one.points.size(); ++i) {
        least = std::min(least, one.points[i].y());
        most = std::max(most, one.points[i].y());
        if (i > 0 || one.closed)
          length +=
              PhVector2f(
                  one.points[i] -
                  one.points[(i + one.points.size() - 1) % one.points.size()])
                  .norm();
      }
    return PhVector3f(length, least, most);
  };
  const PhVector3f before = measure(around), after = measure(lines);
  EXPECT_LT(after.x(), before.x() * 0.6f);
  EXPECT_GT(after.x(), before.x() * 0.4f);
  // As tall as they were, but for the round one.
  EXPECT_NEAR(after.y(), before.y(), 0.02f);
  EXPECT_NEAR(after.z(), before.z(), 0.02f);
  // What is known of a letter is used again.
  EXPECT_EQ(phLaserLinesOf(drawing, {100.0f, 100.0f}, font, &middles).size(),
            7u);
}

// ── Points ─────────────────────────────────────────────────────────────────

TEST(PhLaserPlan, StepsAreNeverLongerThanTheyMayBe) {
  PhLaserPace pace;
  const auto plan = phLaserPlan({line({{-0.9f, 0.0f}, {0.9f, 0.0f}}),
                                 line({{0.9f, 0.8f}, {-0.9f, -0.7f}})},
                                {}, pace, kPlenty);
  EXPECT_EQ(plan.lines, 2u);
  const Ways ways = waysOf(plan.points);
  EXPECT_LE(ways.longestLit, pace.lineStep * 2.0f + 1e-4f);
  EXPECT_LE(ways.longestDark, pace.jumpStep * 2.0f + 1e-4f);
  EXPECT_NEAR(ways.lit, 1.8f + std::hypot(1.8f, 1.5f), 1e-3f);
}

TEST(PhLaserPlan, GoesTheShortWayRound) {
  // Given so that going through them in order is a way across for each.
  PhLaserLines lines;
  for (int i = 0; i < 10; ++i) {
    const float x = static_cast<float>((i * 7) % 10) * 0.18f - 0.8f;
    lines.push_back(line({{x, -0.5f}, {x, 0.5f}}));
  }
  const auto plan = phLaserPlan(lines, {}, {}, kPlenty);
  // Up one and down the next, and back to where it began: twice across.
  std::vector<PhLaserPoint> round = plan.points;
  phLaserJump(round, {round.back().x, round.back().y},
              {round.front().x, round.front().y}, 0.04f);
  EXPECT_NEAR(waysOf(round).dark, 2 * 9 * 0.18f, 0.02f);
}

TEST(PhLaserPlan, BeginsAClosedLineWhereItIsNearest) {
  const auto plan = phLaserPlan(
      {line({{0.9f, 0.9f}, {0.2f, 0.9f}, {0.2f, 0.2f}, {0.9f, 0.2f}}, true)},
      {}, {}, kPlenty);
  ASSERT_FALSE(plan.empty());
  EXPECT_NEAR(plan.points.front().x, 0.2f, 1e-5f);
  EXPECT_NEAR(plan.points.front().y, 0.2f, 1e-5f);
  EXPECT_NEAR(plan.points.back().x, 0.2f, 1e-5f);
  EXPECT_NEAR(waysOf(plan.points).lit, 4 * 0.7f, 1e-3f);
  EXPECT_NEAR(waysOf(plan.points).dark, 0.0f, 1e-6f);
}

TEST(PhLaserPlan, WaitsAtCornersAndNotOnCurves) {
  PhLaserPace pace;
  pace.cornerPoints = 8;
  const auto waits = [&](const PhLaserLine &one) {
    const auto plan = phLaserPlan({one}, {}, pace, kPlenty);
    int count = 0;
    for (size_t i = 1; i < plan.points.size(); ++i)
      count += plan.points[i].isLit() && plan.points[i - 1].isLit() &&
               between(plan.points[i - 1], plan.points[i]) < 1e-6f;
    return count;
  };
  EXPECT_EQ(waits(line({{-0.5f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.5f}})), 4);
  EXPECT_EQ(waits(line({{-0.5f, 0.0f}, {0.5f, 0.0f}, {-0.5f, 0.0f}})), 8);
  std::vector<PhVector2f> arc;
  for (int i = 0; i <= 90; ++i)
    arc.emplace_back(0.5f * std::cos(static_cast<float>(i) * 0.03f),
                     0.5f * std::sin(static_cast<float>(i) * 0.03f));
  EXPECT_EQ(waits(line(arc)), 0);
}

TEST(PhLaserPlan, ACurveOfManyPointsTakesNoMoreThanItsLength) {
  std::vector<PhVector2f> arc;
  for (int i = 0; i <= 5000; ++i)
    arc.emplace_back(0.5f * std::cos(static_cast<float>(i) * 0.0005f),
                     0.5f * std::sin(static_cast<float>(i) * 0.0005f));
  const auto plan = phLaserPlan({line(arc)}, {}, {}, kPlenty);
  EXPECT_LT(plan.points.size(), 1.25f / 0.02f + 20);
}

TEST(PhLaserPlan, CutsOffWhatIsOutOfReach) {
  const auto plan = phLaserPlan(
      {line({{-2.0f, 0.5f}, {2.0f, 0.5f}}),
       line({{0.0f, 0.0f}, {3.0f, 0.0f}, {3.0f, -0.5f}, {0.0f, -0.5f}}, true),
       line({{5.0f, 5.0f}, {6.0f, 6.0f}}), line({{4.0f, 0.0f}})},
      {}, {}, kPlenty);
  for (const PhLaserPoint &p : plan.points) {
    EXPECT_LE(std::abs(p.x), 1.0f);
    EXPECT_LE(std::abs(p.y), 1.0f);
  }
  EXPECT_NEAR(waysOf(plan.points).lit, 2.0f + 2.5f, 1e-3f);
}

TEST(PhLaserPlan, PlacesThePicture) {
  PhLaserPlacement placement;
  placement.size = {0.5f, 0.25f};
  placement.position = {0.1f, 0.2f};
  placement.turn = 90.0f; // clockwise: what was up is right
  const PhVector2f up = placement({0.0f, 1.0f});
  EXPECT_NEAR(up.x(), 0.35f, 1e-5f);
  EXPECT_NEAR(up.y(), 0.2f, 1e-5f);
  placement.mirrorY = true;
  EXPECT_NEAR(placement({0.0f, 1.0f}).x(), -0.15f, 1e-5f);
}

TEST(PhLaserPlan, KeepsToTheMostPointsAndSaysWhatIsLeftOut) {
  PhLaserLines lines;
  for (int i = 0; i < 100; ++i) {
    const float y = static_cast<float>(i) * 0.02f - 1.0f;
    lines.push_back(line({{-1.0f, y}, {1.0f, y}}));
  }
  const auto plan = phLaserPlan(lines, {}, {}, 2000);
  EXPECT_LE(plan.points.size(), 2010u);
  EXPECT_GT(plan.lines, 5u);
  EXPECT_EQ(plan.lines + plan.leftOut, 100u);
}

TEST(PhLaserPlan, NumbersThatAreNoneAreLeftOut) {
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
  constexpr float kEver = std::numeric_limits<float>::infinity();
  const auto plan = phLaserPlan(
      {line({{kNone, 0.0f}, {kEver, 0.0f}}),
       line({{0.0f, 0.0f}, {kNone, 0.0f}, {0.5f, 0.0f}}), line({}),
       line({{0.5f, 0.0f}, {1e30f, -1e30f}, {0.0f, 0.0f}, {-1e38f, 0.0f}}),
       PhLaserLine{{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}}, {}, false}},
      {}, {}, kPlenty);
  EXPECT_EQ(plan.lines, 2u);
  for (const PhLaserPoint &p : plan.points)
    EXPECT_TRUE(std::isfinite(p.x) && std::isfinite(p.y));
}

// ── From the side ──────────────────────────────────────────────────────────

// A projector two metres from a wall, turned away from it to the side and up:
// what it is told is where its beam goes, by the slope of it.
struct Aside {
  float yaw = 0.5f, pitch = 0.3f; // radians
  static constexpr float Reach = 0.4f;

  // Metres on the wall.
  PhVector2f wall(const PhVector2f &told) const {
    const float x = told.x() * Reach, y = told.y() * Reach;
    const float up = y * std::cos(pitch) + std::sin(pitch);
    const float ahead = std::cos(pitch) - y * std::sin(pitch);
    const float across = x * std::cos(yaw) + ahead * std::sin(yaw);
    const float away = ahead * std::cos(yaw) - x * std::sin(yaw);
    return {2.0f * across / away, 2.0f * up / away};
  }
  // And back.
  PhVector2f told(const PhVector2f &wall) const {
    const float across = wall.x() / 2.0f, up = wall.y() / 2.0f;
    const float x = across * std::cos(yaw) - std::sin(yaw);
    const float ahead = across * std::sin(yaw) + std::cos(yaw);
    const float y = up * std::cos(pitch) - ahead * std::sin(pitch);
    const float away = ahead * std::cos(pitch) + up * std::sin(pitch);
    return {x / away / Reach, y / away / Reach};
  }
  // Of a square there, upright, `half` a side to each side of `middle`.
  PhLaserCorners corners(const PhVector2f &middle, float half) const {
    const auto at = [&](float x, float y) {
      return told({middle.x() + x * half, middle.y() + y * half});
    };
    return {at(-1.0f, 1.0f), at(1.0f, 1.0f), at(1.0f, -1.0f), at(-1.0f, -1.0f)};
  }
};

TEST(PhLaserCorners, ACircleIsRoundOnAWallSeenFromTheSide) {
  const Aside projector;
  const PhVector2f there = projector.wall(projector.told({1.0f, 0.5f}));
  ASSERT_NEAR(there.x(), 1.0f, 1e-4f);
  ASSERT_NEAR(there.y(), 0.5f, 1e-4f);

  std::vector<PhVector2f> circle;
  for (int i = 0; i < 200; ++i)
    circle.emplace_back(std::cos(static_cast<float>(i) * 0.0314159f),
                        std::sin(static_cast<float>(i) * 0.0314159f));
  const PhVector2f middle = projector.wall({0.0f, 0.0f});
  // Half as large as the square, and to the upper right in it.
  PhLaserPlacement placement;
  placement.size = {0.5f, 0.5f};
  placement.position = {0.3f, 0.2f};
  const auto farOff = [&](const PhLaserPlacement &with) {
    float worst = 0.0f;
    size_t lit = 0;
    for (const PhLaserPoint &p :
         phLaserPlan({line(circle, true)}, with, {}, kPlenty).points) {
      if (!p.isLit())
        continue;
      ++lit;
      const PhVector2f at = projector.wall({p.x, p.y});
      worst = std::max(worst,
                       std::abs(std::hypot(at.x() - middle.x() - 0.3f * 0.4f,
                                           at.y() - middle.y() - 0.2f * 0.4f) -
                                0.5f * 0.4f));
    }
    EXPECT_GT(lit, 50u);
    return worst;
  };
  placement.corners = projector.corners(middle, 0.4f);
  ASSERT_TRUE(placement.corners.arePossible());
  EXPECT_LT(farOff(placement), 0.001f); // a millimetre
  placement.corners = {};
  EXPECT_GT(farOff(placement), 0.02f);
}

TEST(PhLaserCorners, TheSquareGoesFromCornerToCorner) {
  PhLaserPlacement placement;
  placement.corners = {
      {-0.9f, 0.5f}, {0.7f, 0.9f}, {0.6f, -0.8f}, {-0.8f, -0.4f}};
  const auto plan = phLaserPlan(
      {line({{-1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, -1.0f}, {-1.0f, -1.0f}},
            true)},
      placement, {}, kPlenty);
  for (const PhVector2f &corner :
       {placement.corners.topLeft, placement.corners.topRight,
        placement.corners.bottomRight, placement.corners.bottomLeft}) {
    float nearest = 9.0f;
    for (const PhLaserPoint &p : plan.points)
      nearest =
          std::min(nearest, std::hypot(p.x - corner.x(), p.y - corner.y()));
    EXPECT_LT(nearest, 1e-4f);
  }
  // The mirrors go no faster for it, however much closer one side is.
  EXPECT_LE(waysOf(plan.points).longestLit, 0.0201f);
  // Its middle is where its diagonals cross.
  const auto dot = phLaserPlan({line({{0.0f, 0.0f}})}, placement, {}, kPlenty);
  const auto side = [&](const PhVector2f &a, const PhVector2f &b) {
    const PhLaserPoint &p = dot.points.front();
    return (b.x() - a.x()) * (p.y - a.y()) - (b.y() - a.y()) * (p.x - a.x());
  };
  EXPECT_NEAR(side(placement.corners.topLeft, placement.corners.bottomRight),
              0.0f, 1e-4f);
  EXPECT_NEAR(side(placement.corners.topRight, placement.corners.bottomLeft),
              0.0f, 1e-4f);
}

TEST(PhLaserCorners, WhatIsBehindTheProjectorDoesNotComeInFromTheOtherSide) {
  // Further to the right the wall goes away to where no beam meets it.
  PhLaserPlacement placement;
  placement.corners = {
      {-0.9f, 0.9f}, {0.3f, 0.2f}, {0.3f, -0.2f}, {-0.9f, -0.9f}};
  ASSERT_TRUE(placement.corners.arePossible());
  const auto plan = phLaserPlan(
      {line({{0.0f, 0.5f}, {-60.0f, 0.5f}}),
       line({{0.0f, 0.1f}, {60.0f, 0.1f}}),
       line({{-50.0f, -0.3f}, {50.0f, -0.3f}, {50.0f, -0.4f}, {-50.0f, -0.4f}},
            true)},
      placement, {}, kPlenty);
  size_t lit = 0;
  for (const PhLaserPoint &p : plan.points) {
    ASSERT_TRUE(std::isfinite(p.x) && std::isfinite(p.y));
    if (!p.isLit())
      continue;
    ++lit;
    // Where the upper and the lower edge would meet: what goes to the right
    // comes near to that, and what is behind would be on the other side of it.
    EXPECT_LT(p.x, -0.9f + 0.9f * 1.2f / 0.7f);
  }
  EXPECT_GT(lit, 100u);
  EXPECT_EQ(plan.leftOut, 0u);
}

TEST(PhLaserCorners, OnlyWhatASquareCanLookLikeIsPossible) {
  PhLaserCorners corners;
  EXPECT_TRUE(corners.arePossible());
  std::swap(corners.topLeft, corners.topRight); // crossed over
  EXPECT_FALSE(corners.arePossible());
  std::swap(corners.bottomLeft, corners.bottomRight); // mirrored
  EXPECT_TRUE(corners.arePossible());
  corners = {};
  corners.topRight = {-0.2f, -0.2f}; // between the others
  EXPECT_FALSE(corners.arePossible());
  corners.topRight = {0.0f, 0.0f}; // in a line with two of them
  EXPECT_FALSE(corners.arePossible());
  PhLaserPlacement placement;
  placement.corners = corners;
  EXPECT_TRUE(
      phLaserPlan({line({{0.0f, 0.0f}, {0.5f, 0.0f}})}, placement, {}, kPlenty)
          .empty());
  corners = {};
  corners.topLeft = {std::numeric_limits<float>::quiet_NaN(), 1.0f};
  EXPECT_FALSE(corners.arePossible());
}

// ── Walls that are not flat ────────────────────────────────────────────────

// Somebody looks along Z at a wall, and a projector beside and below them does
// too. Both have what they see from -1 to 1.
struct Curved {
  enum class Kind { Column, Corner } kind;
  static constexpr float Reach = 0.4f;
  static constexpr float Across = 0.6f, Up = -0.3f; // of the projector, metres

  // How far a way from (x, y) goes along Z until it meets the wall.
  float meets(float x, float dx) const {
    if (kind == Kind::Corner) {
      // Two walls, four metres off where they meet.
      const float right = (4.0f - x * 0.7f) / (1.0f + dx * 0.7f);
      const float left = (4.0f + x * 0.7f) / (1.0f - dx * 0.7f);
      return std::min(right, left);
    }
    // Round an upright line five metres off, two metres thick each way.
    const float a = dx * dx + 1.0f, b = x * dx - 5.0f;
    const float c = x * x + 25.0f - 4.0f;
    return (-b - std::sqrt(b * b - a * c)) / a;
  }
  PhVector2f told(const PhVector2f &seen) const {
    const float dx = seen.x() * Reach, dy = seen.y() * Reach;
    const float z = meets(0.0f, dx);
    return {(dx * z - Across) / z / Reach, (dy * z - Up) / z / Reach};
  }
  PhVector2f seen(const PhVector2f &told) const {
    const float dx = told.x() * Reach, dy = told.y() * Reach;
    const float z = meets(Across, dx);
    return {(Across + dx * z) / z / Reach, (Up + dy * z) / z / Reach};
  }
  // What somebody comes to who moves each point to where it should be.
  PhLaserWall fitted(int columns, int rows) const {
    PhLaserWall wall = PhLaserWall{}.withGrid(columns, rows);
    wall.isRound = kind == Kind::Column;
    for (int row = 0; row < rows; ++row)
      for (int column = 0; column < columns; ++column) {
        const PhVector2f place = wall.placeOf(column, row);
        wall.moves[static_cast<size_t>(row * columns + column)] =
            told(place) - place;
      }
    return wall;
  }
};

TEST(PhLaserWall, ACircleIsRoundOnAColumnAndInACorner) {
  std::vector<PhVector2f> circle;
  for (int i = 0; i < 200; ++i)
    circle.emplace_back(std::cos(static_cast<float>(i) * 0.0314159f),
                        std::sin(static_cast<float>(i) * 0.0314159f));
  for (const Curved there :
       {Curved{Curved::Kind::Column}, Curved{Curved::Kind::Corner}}) {
    const PhVector2f back = there.seen(there.told({0.3f, 0.5f}));
    ASSERT_NEAR(back.x(), 0.3f, 1e-4f);
    ASSERT_NEAR(back.y(), 0.5f, 1e-4f);
    const auto farOff = [&](const PhLaserWall &wall) {
      PhLaserPlacement placement;
      placement.size = {0.5f, 0.5f};
      placement.position = {0.1f, -0.1f};
      placement.wall = wall;
      float worst = 0.0f;
      size_t lit = 0;
      const auto plan =
          phLaserPlan({line(circle, true)}, placement, {}, kPlenty);
      EXPECT_LE(waysOf(plan.points).longestLit, 0.0201f);
      for (const PhLaserPoint &p : plan.points) {
        if (!p.isLit())
          continue;
        ++lit;
        const PhVector2f at = there.seen({p.x, p.y});
        worst = std::max(
            worst, std::abs(std::hypot(at.x() - 0.1f, at.y() + 0.1f) - 0.5f));
      }
      EXPECT_GT(lit, 50u);
      return worst;
    };
    EXPECT_GT(farOff({}), 0.1f);
    EXPECT_LT(farOff(there.fitted(5, 5)), 0.01f);
    EXPECT_LT(farOff(there.fitted(9, 9)), 0.004f);
  }
}

TEST(PhLaserWall, AFlatOneChangesNothing) {
  PhLaserPlacement placement;
  placement.corners.topRight = {0.8f, 0.7f};
  const PhLaserLines lines = {
      line({{-0.9f, 0.3f}, {0.8f, 0.4f}, {0.1f, -0.7f}}, true),
      line({{0.5f, 0.5f}})};
  const auto before = phLaserPlan(lines, placement, {}, kPlenty);
  placement.wall = placement.wall.withGrid(7, 4);
  EXPECT_TRUE(placement.wall.isFlat());
  EXPECT_EQ(phLaserPlan(lines, placement, {}, kPlenty).points, before.points);
}

TEST(PhLaserWall, IsMovedByItsPointsAndLastSeenFromTheSide) {
  PhLaserPlacement placement;
  placement.corners = {
      {-0.9f, 0.5f}, {0.7f, 0.9f}, {0.6f, -0.8f}, {-0.8f, -0.4f}};
  const auto dot = [&](const PhVector2f &at) {
    const auto plan = phLaserPlan({line({at})}, placement, {}, kPlenty);
    return PhVector2f{plan.points.front().x, plan.points.front().y};
  };
  const PhVector2f wanted = dot({0.2f, -0.1f});
  const PhVector2f edge = dot({1.0f, 0.0f});
  placement.wall.moves[4] = {0.2f, -0.1f}; // the middle of three by three
  EXPECT_NEAR(dot({0.0f, 0.0f}).x(), wanted.x(), 1e-5f);
  EXPECT_NEAR(dot({0.0f, 0.0f}).y(), wanted.y(), 1e-5f);
  EXPECT_NEAR(dot({1.0f, 0.0f}).x(), edge.x(), 1e-5f);

  // What is straight has its bend at the line of the grid, or none.
  PhLaserWall wall;
  wall.moves[4] = {0.0f, 0.4f};
  wall.isRound = false;
  EXPECT_NEAR(wall({0.5f, 0.0f}).y(), 0.2f, 1e-6f);
  EXPECT_NEAR(wall({0.01f, 0.0f}).y(), 0.396f, 1e-6f);
  wall.isRound = true;
  EXPECT_GT(wall({0.5f, 0.0f}).y(), 0.2f);
  EXPECT_NEAR(wall({0.01f, 0.0f}).y(), 0.4f, 1e-3f);
  // Beside the square it goes on as at its edge.
  wall.moves[5] = {0.1f, 0.0f};
  EXPECT_NEAR(wall({3.0f, 0.0f}).x(), 3.1f, 1e-6f);
}

TEST(PhLaserWall, KeepsItsShapeWithMorePoints) {
  const PhLaserWall wall = Curved{Curved::Kind::Column}.fitted(5, 3);
  const PhLaserWall more = wall.withGrid(9, 5);
  ASSERT_EQ(more.moves.size(), 45u);
  for (float x = -1.0f; x <= 1.0f; x += 0.1f)
    EXPECT_LT((wall({x, 0.3f}) - more({x, 0.3f})).norm(), 0.01f) << x;
  const PhLaserWall again = more.withGrid(5, 3);
  for (size_t i = 0; i < wall.moves.size(); ++i)
    EXPECT_LT((wall.moves[i] - again.moves[i]).norm(), 1e-5f) << i;
}

TEST(PhLaserWall, IsMendedWhateverItIsReadAs) {
  const float none = std::numeric_limits<float>::quiet_NaN();
  PhLaserWall wall;
  wall.columns = -4;
  wall.rows = 1000000;
  wall = wall.mended();
  EXPECT_EQ(wall.columns, 2);
  EXPECT_EQ(wall.rows, PhLaserWall::Most);
  EXPECT_EQ(wall.moves.size(), 2u * PhLaserWall::Most);
  EXPECT_TRUE(wall.isFlat());
  wall = {};
  wall.moves[0] = {none, 0.0f};
  wall.moves[1] = {90.0f, -0.5f};
  wall = wall.mended();
  EXPECT_EQ(wall.moves[0], (PhVector2f{0.0f, 0.0f}));
  EXPECT_EQ(wall.moves[1], (PhVector2f{1.0f, -0.5f}));
}

TEST(PhLaserWall, WhatGoesFarOutsideTakesNoLonger) {
  PhLaserPlacement placement;
  placement.wall = Curved{Curved::Kind::Column}.fitted(17, 17);
  std::vector<float> parts;
  placement.wall.divide(parts, {-1e6f, -0.9f}, {1e6f, 0.9f});
  // Across the square and up it, and once more at each line of the grid.
  EXPECT_LE(parts.size(), 100u + 100u + 34u);
  EXPECT_TRUE(std::ranges::is_sorted(parts));
  EXPECT_EQ(parts.back(), 1.0f);
  parts.clear();
  placement.wall.divide(parts, {0.2f, 0.2f}, {0.2f, 0.2f});
  EXPECT_EQ(parts, std::vector<float>{1.0f});
  const auto plan = phLaserPlan({line({{-1e6f, 0.1f}, {1e6f, 0.1f}})},
                                placement, {}, kPlenty);
  for (const PhLaserPoint &p : plan.points)
    EXPECT_TRUE(std::abs(p.x) <= 1.0f && std::abs(p.y) <= 1.0f);
}

// ── Safety ─────────────────────────────────────────────────────────────────

TEST(PhLaserSafety, NothingIsBrighterThanItMayBe) {
  PhLaserSafety safety;
  safety.setLimits({.brightness = 0.25f});
  const PhLaserPoint out = safety.pass({0.0f, 0.0f, 1.0f, 7.0f, -1.0f});
  EXPECT_FLOAT_EQ(out.r, 0.25f);
  EXPECT_FLOAT_EQ(out.g, 0.25f);
  EXPECT_FLOAT_EQ(out.b, 0.0f);
  constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
  const PhLaserPoint none = safety.pass({kNone, 0.0f, kNone, 1.0f, 1.0f});
  EXPECT_FLOAT_EQ(none.x, 0.0f);
  EXPECT_FALSE(none.isLit());
}

TEST(PhLaserSafety, NoLightInAZoneNorOnTheWayAcrossIt) {
  const PhLaserZone zone{{0.0f, 0.0f}, {0.2f, 0.2f}};
  for (const int delay : {0, 5}) {
    PhLaserSafety safety;
    safety.setLimits({.zones = {zone}, .colorDelay = delay});
    // With steps that go clean over it, too.
    for (const float step : {0.01f, 0.05f, 0.5f}) {
      float before = -0.9f;
      for (float x = -0.9f; x <= 0.9f; x += step) {
        const PhLaserPoint out = safety.pass({x, 0.05f, 1.0f, 1.0f, 1.0f});
        if (zone.touches({before, 0.05f}, {x, 0.05f})) {
          EXPECT_FALSE(out.isLit()) << x << " step " << step;
        }
        before = x;
      }
    }
    // Past it there is light again.
    PhLaserPoint out;
    for (int i = 0; i < 20; ++i)
      out = safety.pass({0.5f + static_cast<float>(i) * 0.02f, 0.5f, 1.0f});
    EXPECT_TRUE(out.isLit());
  }
}

TEST(PhLaserSafety, ABeamThatStandsIsTurnedOffUntilItGoesOn) {
  PhLaserSafety safety;
  safety.setLimits({.mostStanding = 50});
  int lit = 0;
  for (int i = 0; i < 1000; ++i) // it trembles, and stands all the same
    lit += safety.pass({0.3f + 0.002f * static_cast<float>(i % 2), 0.3f, 1.0f})
               .isLit();
  EXPECT_EQ(lit, 50);
  EXPECT_EQ(safety.stopped(), 950u);
  EXPECT_TRUE(safety.pass({0.4f, 0.3f, 1.0f}).isLit());
}

TEST(PhLaserSafety, LightComesLaterAsItIsTold) {
  PhLaserSafety safety;
  safety.setLimits({.colorDelay = 3});
  std::vector<bool> lit;
  for (int i = 0; i < 8; ++i)
    lit.push_back(
        safety.pass({static_cast<float>(i) * 0.1f, 0.0f, i < 2 ? 1.0f : 0.0f})
            .isLit());
  EXPECT_EQ(lit, (std::vector<bool>{false, false, false, true, true, false,
                                    false, false}));
}

// ── The stream ─────────────────────────────────────────────────────────────

TEST(PhLaserStream, GoesFromOnePictureToTheNextInTheDark) {
  const auto one = std::make_shared<PhLaserPlan>(
      phLaserPlan({line({{-0.8f, 0.0f}, {-0.2f, 0.0f}})}, {}, {}, kPlenty));
  const auto other = std::make_shared<PhLaserPlan>(phLaserPlan(
      {line({{0.8f, 0.5f}, {0.2f, 0.5f}}, false, kRed)}, {}, {}, kPlenty));
  int asked = 0;
  PhLaserStream stream([&]() -> std::shared_ptr<const PhLaserPlan> {
    ++asked;
    return asked < 3 ? one : asked < 5 ? other : nullptr;
  });
  stream.restart();
  const auto points = taken(stream, 2000);
  EXPECT_FALSE(points.front().isLit());
  const Ways ways = waysOf(points);
  EXPECT_LE(ways.longestLit, 0.0201f);
  EXPECT_LE(ways.longestDark, 0.0801f);
  EXPECT_NEAR(ways.lit, 4 * 0.6f, 1e-3f);
  // With nothing more to draw it is dark in the middle.
  EXPECT_EQ(points.back(), PhLaserPoint{});
}

TEST(PhLaserStream, ADotAloneIsTurnedOff) {
  const auto dot = std::make_shared<PhLaserPlan>(
      phLaserPlan({line({{0.3f, 0.3f}})}, {}, {}, kPlenty));
  PhLaserStream stream([&] { return dot; });
  stream.setLimits({.mostStanding = 100});
  const auto points = taken(stream, 5000);
  EXPECT_EQ(std::ranges::count_if(
                points, [](const PhLaserPoint &p) { return p.isLit(); }),
            100);
  EXPECT_GT(stream.stopped(), 0u);
}

// ── Mirrors ────────────────────────────────────────────────────────────────

// How near the beam comes to the corners of a square.
float worstCorner(const PhLaserPace &pace, float lag) {
  const std::vector<PhVector2f> corners = {
      {-0.5f, -0.5f}, {0.5f, -0.5f}, {0.5f, 0.5f}, {-0.5f, 0.5f}};
  const auto plan = phLaserPlan({line(corners, true)}, {}, pace, kPlenty);
  const auto beam = phLaserMirrored(plan.points, 20000, lag);
  float worst = 0.0f;
  for (const PhVector2f &corner : corners) {
    float nearest = 10.0f;
    for (const PhLaserPoint &p : beam)
      nearest =
          std::min(nearest, std::hypot(p.x - corner.x(), p.y - corner.y()));
    worst = std::max(worst, nearest);
  }
  return worst;
}

TEST(PhLaserMirrors, AreBehindByTheirLag) {
  std::vector<PhLaserPoint> points;
  for (int i = 0; i < 400; ++i)
    points.push_back({static_cast<float>(i) * 0.002f, 0.0f, 1.0f});
  const auto beam = phLaserMirrored(points, 20000, 0.0005f); // ten points
  EXPECT_NEAR(beam[350].x, points[340].x, 0.001f);
  EXPECT_EQ(phLaserMirrored(points, 20000, 0.0f), points);
}

TEST(PhLaserMirrors, WaitingAtCornersMakesThemSharp) {
  PhLaserPace hasty, patient;
  hasty.cornerPoints = 0;
  patient.cornerPoints = 24;
  constexpr float kLag = 0.0002f;
  EXPECT_LT(worstCorner(patient, kLag), 0.005f);
  EXPECT_GT(worstCorner(hasty, kLag), 3.0f * worstCorner(patient, kLag));
}

} // namespace
