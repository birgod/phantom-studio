#include "PhLaserPlan.hpp"

#include <core/PhVectorPicture.hpp>
#include <font/PhFontFace.hpp>
#include <render/PhDrawing.hpp>
#include "PhLaserLines.hpp"
#include "PhLaserMirrors.hpp"
#include "PhLaserSafety.hpp"
#include "PhLaserStream.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>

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
  const auto lines = phLaserLinesOf(drawing, {200.0f, 100.0f}, nullptr);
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
  const auto lines = phLaserLinesOf(drawing, {100.0f, 100.0f}, nullptr);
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
  const auto lines = phLaserLinesOf(drawing, {10.0f, 10.0f}, nullptr);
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
std::string aFont() {
  for (const char *root : {"/usr/share/fonts", "/System/Library/Fonts",
                           "/Library/Fonts", "C:/Windows/Fonts"}) {
    std::error_code none;
    for (const auto &file :
         std::filesystem::recursive_directory_iterator(root, none))
      if (file.path().filename() == "DejaVuSans.ttf" ||
          file.path().filename() == "Arial.ttf" ||
          file.path().filename() == "arial.ttf")
        return file.path().string();
  }
  return {};
}

TEST(PhLaserLines, LettersAreWhereADrawingShowsThem) {
  PhFontFace face;
  if (const std::string file = aFont(); file.empty() || !face.open(file))
    GTEST_SKIP() << "no font on this machine";
  PhDrawing drawing;
  drawing.text("Beam\n8", {60.0f, 40.0f}, 20.0f, kWhite, PhTextAlign::Center,
               30.0f);
  const auto lines = phLaserLinesOf(drawing, {100.0f, 100.0f}, &face);
  // B 3, e 2, a 2, m 1 and 8 3.
  EXPECT_EQ(lines.size(), 11u);
  PhDrawingShape shown;
  shown.setFrame({{100.0f, 100.0f}, {100.0f, 100.0f}, false});
  shown.add(*drawing.parts().front(), &face);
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
       PhLaserLine{{{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}}, {}, false}},
      {}, {}, kPlenty);
  EXPECT_EQ(plan.lines, 1u);
  for (const PhLaserPoint &p : plan.points)
    EXPECT_TRUE(std::isfinite(p.x) && std::isfinite(p.y));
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
