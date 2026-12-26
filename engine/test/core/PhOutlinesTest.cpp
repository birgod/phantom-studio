#include <core/PhOutlines.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// Shapes by the lines around them: put together, taken apart and drawn along.
namespace {

using namespace PhOutlines;

Outline box(float x0, float y0, float x1, float y1) {
  return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}
Outline turned(Outline outline) {
  std::ranges::reverse(outline);
  return outline;
}
double areaOf(std::span<const Outline> outlines) {
  double area = 0.0;
  for (const Outline &outline : outlines)
    for (size_t i = 0; i < outline.size(); ++i) {
      const PhVector2f &a = outline[i], &b = outline[(i + 1) % outline.size()];
      area += (static_cast<double>(a.x()) * b.y() -
               static_cast<double>(b.x()) * a.y()) /
              2.0;
    }
  return area;
}
double areaOf(const Triangles &made) {
  double area = 0.0;
  for (size_t i = 0; i < made.indices.size(); i += 3) {
    const PhVector2f &a = made.points[made.indices[i]],
                     &b = made.points[made.indices[i + 1]],
                     &c = made.points[made.indices[i + 2]];
    const double one =
        (b.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (b.y() - a.y());
    EXPECT_GE(one, -1e-6) << "they go round to the left";
    area += one / 2.0;
  }
  return area;
}

} // namespace

TEST(PhOutlinesTest, WhatLiesOverEachOtherIsOneShape) {
  const std::vector<Outline> two = {box(0, 0, 2, 2), box(1, 1, 3, 3)};
  const auto both = enclosed(two);
  ASSERT_EQ(both.size(), 1u);
  EXPECT_NEAR(areaOf(both), 7.0, 1e-5);
  // Whichever way round they were drawn.
  const std::vector<Outline> other = {turned(two[0]), turned(two[1])};
  EXPECT_NEAR(areaOf(enclosed(other)), 7.0, 1e-5);
}

TEST(PhOutlinesTest, TheRuleSaysWhatIsAHole) {
  const std::vector<Outline> same = {box(0, 0, 4, 4), box(1, 1, 3, 3)};
  EXPECT_NEAR(areaOf(enclosed(same, Rule::NonZero)), 16.0, 1e-5);
  EXPECT_NEAR(areaOf(enclosed(same, Rule::EvenOdd)), 12.0, 1e-5);
  const std::vector<Outline> against = {box(0, 0, 4, 4),
                                        turned(box(1, 1, 3, 3))};
  const auto ring = enclosed(against, Rule::NonZero);
  EXPECT_EQ(ring.size(), 2u);
  EXPECT_NEAR(areaOf(ring), 12.0, 1e-5);
}

TEST(PhOutlinesTest, WhatIsInBoth) {
  const std::vector<Outline> one = {box(0, 0, 2, 2)}, two = {box(1, 1, 3, 3)},
                             away = {box(5, 5, 6, 6)};
  EXPECT_NEAR(areaOf(common(one, two)), 1.0, 1e-5);
  EXPECT_TRUE(common(one, away).empty());
}

TEST(PhOutlinesTest, WhatIsNoNumberIsPassedOver) {
  const float no = std::numeric_limits<float>::quiet_NaN();
  const float much = std::numeric_limits<float>::infinity();
  Outline broken = box(0, 0, 1, 1);
  broken.insert(broken.begin() + 1, {{no, 0.0f}, {much, 1.0f}});
  const std::vector<Outline> one = {broken, {}, {{0, 0}, {1, 1}}};
  EXPECT_NEAR(areaOf(enclosed(one)), 1.0, 1e-5);
}

// As the walls and the roof of a drawn house do: edges that are the same line,
// or nearly so, for a part of their way. In less than double precision, a
// corner of them goes missing.
TEST(PhOutlinesTest, TrianglesKeepToEveryLineOfShapesSideBySide) {
  std::vector<Outline> shapes;
  for (int i = 0; i < 40; ++i) {
    const float x = 0.37f * i, y = 0.11f * (i % 7);
    shapes.push_back(box(x, y, x + 0.37f, y + 1.0f));
    shapes.push_back({{x, y + 1.0f}, {x + 0.37f, y + 1.0f}, {x + 0.2f, 2.0f}});
    shapes.push_back(box(x, y + 0.5f, x + 1.11f, y + 0.6f));
  }
  const Triangles made = triangles(shapes, false);
  EXPECT_NEAR(areaOf(made), areaOf(enclosed(shapes)), 1e-3);
  // The middle of each is wholly on one side of every shape.
  std::vector<Inside> insides;
  for (const Outline &shape : shapes)
    insides.emplace_back(std::span(&shape, 1));
  for (size_t i = 0; i < made.indices.size(); i += 3) {
    PhVector2f corners[3];
    for (int k = 0; k < 3; ++k)
      corners[k] = made.points[made.indices[i + k]];
    const PhVector2f middle{
        (corners[0].x() + corners[1].x() + corners[2].x()) / 3.0f,
        (corners[0].y() + corners[1].y() + corners[2].y()) / 3.0f};
    for (size_t s = 0; s < insides.size(); ++s)
      for (const PhVector2f &corner : corners) {
        const PhVector2f near{middle.x() + (corner.x() - middle.x()) * 0.98f,
                              middle.y() + (corner.y() - middle.y()) * 0.98f};
        // Not where it is a hair's breadth wide.
        const double area = std::abs((corners[1].x() - corners[0].x()) *
                                         (corners[2].y() - corners[0].y()) -
                                     (corners[2].x() - corners[0].x()) *
                                         (corners[1].y() - corners[0].y()));
        if (area > 1e-3) {
          ASSERT_EQ(insides[s].contains(near), insides[s].contains(middle))
              << "triangle " << i / 3 << ", shape " << s;
        }
      }
  }
}

TEST(PhOutlinesTest, ALineIsAsWideAsItsPen) {
  const std::vector<PhVector2f> line = {{0, 0}, {10, 0}};
  Pen pen;
  pen.width = 2.0f;
  EXPECT_NEAR(areaOf(stroke(line, false, pen)), 20.0, 1e-4);
  pen.cap = Pen::Cap::Square;
  EXPECT_NEAR(areaOf(stroke(line, false, pen)), 24.0, 1e-4);
  pen.cap = Pen::Cap::Round;
  pen.tolerance = 0.0005f;
  EXPECT_NEAR(areaOf(stroke(line, false, pen)), 20.0 + std::numbers::pi, 0.01);
}

TEST(PhOutlinesTest, ACornerIsAsItsPenMakesIt) {
  const Outline square = box(0, 0, 10, 10);
  Pen pen;
  pen.width = 2.0f;
  pen.tolerance = 0.0005f;
  EXPECT_NEAR(areaOf(stroke(square, true, pen)), 144.0 - 64.0, 1e-3);
  pen.join = Pen::Join::Bevel;
  EXPECT_NEAR(areaOf(stroke(square, true, pen)), 78.0, 1e-3);
  pen.join = Pen::Join::Round;
  EXPECT_NEAR(areaOf(stroke(square, true, pen)), 76.0 + std::numbers::pi, 0.01);
  // Too sharp for a mitre.
  pen.join = Pen::Join::Miter;
  const std::vector<PhVector2f> sharp = {{0, 0}, {10, 0.5f}, {0, 1}};
  float most = 0.0f;
  for (const Outline &outline : stroke(sharp, false, pen))
    for (const PhVector2f &point : outline)
      most = std::max(most, point.x());
  EXPECT_LT(most, 11.1f);
}

// Were the pieces it is made of a hair apart, it would come in parts, with
// slits as deep as it is wide.
TEST(PhOutlinesTest, ABentLineIsInOnePieceAndHasNoSlits) {
  for (int k = 0; k < 60; ++k) {
    const bool closed = k % 2;
    std::vector<PhVector2f> line;
    for (int i = 0; i < 90; ++i) {
      const float a = 2.0f * std::numbers::pi_v<float> * i / 90.0f;
      const float far = 1.0f + 0.2f * std::sin(a * 3.0f + k * 0.7f);
      line.push_back({far * std::cos(a), far * std::sin(a)});
    }
    Pen pen;
    pen.width = 0.1f;
    pen.tolerance = 0.0002f;
    pen.cap = Pen::Cap::Butt;
    pen.join = static_cast<Pen::Join>(k % 3);
    const auto drawn = stroke(line, closed, pen);
    ASSERT_EQ(drawn.size(), closed ? 2u : 1u) << k;
    for (const Outline &outline : drawn)
      for (size_t i = 0; i < outline.size(); ++i) {
        const PhVector2f at = outline[(i + 1) % outline.size()];
        const PhVector2f in(at - outline[i]);
        const PhVector2f out(outline[(i + 2) % outline.size()] - at);
        if (in.norm() > 1e-5f && out.norm() > 1e-5f)
          EXPECT_GT(in.dot(out), -0.5f * in.norm() * out.norm())
              << k << ": " << at.x() << " " << at.y();
      }
  }
}

// Straight back over itself and off to a side.
TEST(PhOutlinesTest, ALineThatGoesBackHasAllOfItsWidth) {
  for (const float way : {1.0f, -1.0f})
    for (const bool upright : {false, true}) {
      std::vector<PhVector2f> line = {
          {0, 0}, {80 * way, 0}, {30 * way, 0}, {30 * way, 30}};
      if (upright)
        for (PhVector2f &p : line)
          p = PhVector2f(p.y(), p.x());
      Pen pen;
      pen.width = 12.0f;
      pen.join = Pen::Join::Bevel;
      EXPECT_NEAR(areaOf(stroke(line, false, pen)), 80.0 * 12.0 + 24.0 * 12.0,
                  1e-2);
      pen.join = Pen::Join::Round;
      pen.tolerance = 0.001f;
      EXPECT_NEAR(areaOf(stroke(line, false, pen)),
                  80.0 * 12.0 + 24.0 * 12.0 + 18.0 * std::numbers::pi, 0.1);
    }
}

// With round corners and ends it is where a disc has been, also in turns that
// are tighter than it is wide.
TEST(PhOutlinesTest, ALineIsWhereADiscHasBeen) {
  uint32_t seed = 7;
  const auto random = [&](float least, float most) {
    seed = seed * 1664525u + 1013904223u;
    return least + (most - least) * static_cast<float>(seed >> 8) / 16777216.0f;
  };
  for (int round = 0; round < 24; ++round) {
    SCOPED_TRACE(round);
    const bool closed = round % 2;
    std::vector<PhVector2f> line;
    if (round % 4 < 2) {
      for (int i = 0; i < 12; ++i)
        line.push_back({random(0.0f, 10.0f), random(0.0f, 10.0f)});
    } else {
      // A curve in steps far shorter than the line is wide, with a hook.
      const float tight = random(0.2f, 3.0f);
      for (int i = 0; i < 60; ++i)
        line.push_back({5.0f + tight * std::cos(0.1f * i),
                        5.0f + tight * std::sin(0.1f * i)});
      line.push_back({random(0.0f, 10.0f), random(0.0f, 10.0f)});
      // Straight back, some of the way.
      const PhVector2f last = line.back(), before = line[line.size() - 2];
      line.push_back(PhVector2f((last + before) * 0.5f));
    }
    Pen pen;
    pen.width = random(0.1f, 2.0f);
    pen.join = Pen::Join::Round;
    pen.cap = Pen::Cap::Round;
    pen.tolerance = 0.0002f;
    std::vector<Outline> been;
    const float half = pen.width * 0.5f;
    for (size_t i = 0; i < line.size(); ++i) {
      Outline disc;
      for (int k = 0; k < 256; ++k) {
        const float a = 2.0f * std::numbers::pi_v<float> * k / 256.0f;
        disc.push_back({line[i].x() + half * std::cos(a),
                        line[i].y() + half * std::sin(a)});
      }
      been.push_back(std::move(disc));
      if (i + 1 == line.size() && !closed)
        continue;
      const PhVector2f &a = line[i], &b = line[(i + 1) % line.size()];
      const PhVector2f along(b - a);
      const PhVector2f off(PhVector2f(-along.y(), along.x()) *
                           (half / along.norm()));
      been.push_back({a - off, b - off, b + off, a + off});
    }
    const auto expected = enclosed(been);
    const auto drawn = stroke(line, closed, pen);
    const double hair = 0.003 * areaOf(expected);
    EXPECT_NEAR(areaOf(without(drawn, expected)), 0.0, hair);
    EXPECT_NEAR(areaOf(without(expected, drawn)), 0.0, hair);
    EXPECT_NEAR(areaOf(triangles(around(line, closed, pen), false)),
                areaOf(drawn), 1e-4);
  }
}

TEST(PhOutlinesTest, WhatIsInOneAndNotInTheOther) {
  const std::vector<Outline> one = {box(0, 0, 4, 4)}, other = {box(1, 1, 5, 3)};
  EXPECT_NEAR(areaOf(without(one, other)), 10.0, 1e-5);
  EXPECT_NEAR(areaOf(without(other, one)), 2.0, 1e-5);
  EXPECT_NEAR(areaOf(without(one, {})), 16.0, 1e-5);
  EXPECT_TRUE(without(one, one).empty());
}

// As far out as a line that wide along the outline goes, or as far in.
TEST(PhOutlinesTest, GrowsAsAWideLineAroundItDoes) {
  uint32_t seed = 1;
  const auto random = [&](float least, float most) {
    seed = seed * 1664525u + 1013904223u;
    return least + (most - least) * static_cast<float>(seed >> 8) / 16777216.0f;
  };
  for (int round = 0; round < 60; ++round) {
    SCOPED_TRACE(round);
    // Some smooth all around, some with corners in and out, some that cross.
    std::vector<Outline> drawn(1);
    const int kind = round % 3;
    const int count = kind == 0 ? 200 : 5 + round % 11;
    const float wave = random(0.0f, 0.45f);
    for (int i = 0; i < count; ++i) {
      const float a =
          6.2831853f * static_cast<float>(i) / static_cast<float>(count);
      const float r = kind == 0 ? 60.0f * (1.0f + wave * std::sin(3.0f * a))
                                : random(20.0f, 90.0f);
      const float turn = kind == 2 ? a * 2.0f : a;
      drawn[0].push_back({r * std::cos(turn), r * std::sin(turn)});
    }
    const auto shape = enclosed(drawn);
    Pen pen;
    pen.join = round % 2 ? Pen::Join::Round : Pen::Join::Bevel;
    pen.tolerance = 0.02f;
    for (const float by : {0.5f, 8.0f, 35.0f, -0.5f, -8.0f, -35.0f}) {
      SCOPED_TRACE(by);
      pen.width = std::abs(by) * 2.0f;
      std::vector<Outline> edge;
      for (const Outline &outline : shape)
        std::ranges::move(stroke(outline, true, pen), std::back_inserter(edge));
      std::vector<Outline> expected;
      if (by > 0.0f) {
        edge.insert(edge.end(), shape.begin(), shape.end());
        expected = enclosed(edge);
      } else {
        expected = without(shape, enclosed(edge));
      }
      const auto made = grown(shape, by, pen);
      // Nothing in one that is not in the other, but for a hair.
      const double hair = 0.004 * std::max(areaOf(shape), 1000.0);
      EXPECT_NEAR(areaOf(without(made, expected)), 0.0, hair);
      EXPECT_NEAR(areaOf(without(expected, made)), 0.0, hair);
    }
  }
}

TEST(PhOutlinesTest, ADashedLineIsInPieces) {
  const std::vector<PhVector2f> line = {{0, 0}, {10, 0}};
  const std::vector<float> lengths = {2.0f, 1.0f};
  const auto pieces = dashed(line, false, lengths, 0.0f);
  ASSERT_EQ(pieces.size(), 4u);
  EXPECT_NEAR(pieces[1].front().x(), 3.0f, 1e-5f);
  EXPECT_NEAR(pieces[1].back().x(), 5.0f, 1e-5f);
  EXPECT_NEAR(pieces[3].back().x(), 10.0f, 1e-5f);
  const auto later = dashed(line, false, lengths, 1.0f);
  EXPECT_NEAR(later[0].back().x(), 1.0f, 1e-5f);
}

// Those of no length are where round ends are drawn, the first at the start.
TEST(PhOutlinesTest, DashesOfNoLengthAreDots) {
  const std::vector<PhVector2f> line = {{0, 0}, {10, 0}};
  const std::vector<float> lengths = {0.0f, 4.0f};
  auto pieces = dashed(line, false, lengths, 0.0f);
  ASSERT_EQ(pieces.size(), 3u);
  for (size_t i = 0; i < pieces.size(); ++i)
    EXPECT_NEAR(pieces[i].front().x(), 4.0f * static_cast<float>(i), 1e-5f);
  pieces = dashed(line, false, lengths, 1.0f);
  ASSERT_EQ(pieces.size(), 2u);
  EXPECT_NEAR(pieces[0].front().x(), 3.0f, 1e-5f);
}
