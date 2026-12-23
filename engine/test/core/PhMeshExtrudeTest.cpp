#include <core/PhMeshExtrude.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

// Flat shapes given a thickness: closed, wound out, and as large as drawn,
// however thin they are and however much is asked off their edges.
namespace {

using PhMeshExtrude::Outline;
using PhMeshExtrude::Settings;
using PhMeshExtrude::Solid;

Outline box(float x0, float y0, float x1, float y1, bool hole = false) {
  Outline outline = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
  if (hole)
    std::reverse(outline.begin(), outline.end());
  return outline;
}
Outline circle(float x, float y, float radius, int points, bool hole = false) {
  Outline outline;
  for (int i = 0; i < points; ++i) {
    const float a = 2.0f * std::numbers::pi_v<float> * i / points;
    outline.push_back({x + radius * std::cos(a), y + radius * std::sin(a)});
  }
  if (hole)
    std::reverse(outline.begin(), outline.end());
  return outline;
}

std::vector<uint32_t> allOf(const Solid &solid) {
  std::vector<uint32_t> all = solid.faces;
  all.insert(all.end(), solid.sides.begin(), solid.sides.end());
  return all;
}

// What it encloses; negative were it inside out.
double volumeOf(const Solid &solid) {
  double volume = 0.0;
  const auto all = allOf(solid);
  for (size_t i = 0; i < all.size(); i += 3) {
    const PhVector3f a = solid.vertices[all[i]].position;
    const PhVector3f b = solid.vertices[all[i + 1]].position;
    const PhVector3f c = solid.vertices[all[i + 2]].position;
    volume += a.dot(b.cross(c)) / 6.0;
  }
  return volume;
}

// Sides of triangles that no other one meets the other way round.
int openEdges(const Solid &solid) {
  using Point = std::tuple<long, long, long>;
  std::map<std::pair<Point, Point>, int> edges;
  const auto at = [&](uint32_t index) {
    const PhVector3f &p = solid.vertices[index].position;
    return Point{std::lround(p.x() * 1e5), std::lround(p.y() * 1e5),
                 std::lround(p.z() * 1e5)};
  };
  const auto all = allOf(solid);
  for (size_t i = 0; i < all.size(); i += 3)
    for (int k = 0; k < 3; ++k) {
      const Point a = at(all[i + k]), b = at(all[i + (k + 1) % 3]);
      if (a == b)
        continue;
      ++edges[{a, b}];
      --edges[{b, a}];
    }
  int open = 0;
  for (const auto &[edge, count] : edges)
    open += count != 0;
  return open;
}

// Triangles that face another way than their vertices say.
int turnedOver(const Solid &solid) {
  int count = 0;
  const auto all = allOf(solid);
  for (size_t i = 0; i < all.size(); i += 3) {
    const auto &a = solid.vertices[all[i]], &b = solid.vertices[all[i + 1]],
               &c = solid.vertices[all[i + 2]];
    const PhVector3f normal =
        (b.position - a.position).cross(c.position - a.position);
    if (normal.norm() < 1e-9f)
      continue;
    count += normal.dot(a.normal + b.normal + c.normal) <= 0.0f;
  }
  return count;
}

void expectSound(const Solid &solid) {
  ASSERT_FALSE(solid.faces.empty());
  EXPECT_EQ(openEdges(solid), 0);
  EXPECT_EQ(turnedOver(solid), 0);
  for (const auto &vertex : solid.vertices) {
    ASSERT_TRUE(std::isfinite(vertex.position.squaredNorm()));
    ASSERT_NEAR(vertex.normal.norm(), 1.0f, 1e-4f);
  }
}

Settings settingsOf(float depth, float bevel, int steps) {
  Settings settings;
  settings.depth = depth;
  settings.bevel = bevel;
  settings.bevelSteps = steps;
  return settings;
}

} // namespace

TEST(PhMeshExtrude, ASquareBecomesABox) {
  const Outline outlines[] = {box(-1, -1, 1, 1)};
  const Solid solid = PhMeshExtrude::extrude(outlines, settingsOf(0.5f, 0, 1));
  expectSound(solid);
  EXPECT_EQ(solid.faces.size() / 3, 4u);
  EXPECT_EQ(solid.sides.size() / 3, 8u);
  EXPECT_NEAR(volumeOf(solid), 2.0, 1e-5);
  // Its corners are corners: every side faces one way.
  for (const uint32_t index : solid.sides) {
    const PhVector3f &n = solid.vertices[index].normal;
    EXPECT_NEAR(std::max(std::abs(n.x()), std::abs(n.y())), 1.0f, 1e-5f);
  }
}

TEST(PhMeshExtrude, ItDoesNotMatterWhichWayRoundItIsDrawn) {
  const Outline outlines[] = {box(-1, -1, 1, 1, true)};
  const Solid solid = PhMeshExtrude::extrude(outlines, settingsOf(0.5f, 0, 1));
  expectSound(solid);
  EXPECT_NEAR(volumeOf(solid), 2.0, 1e-5);
}

TEST(PhMeshExtrude, HolesGoThroughAndOverlapsAreOne) {
  const Outline ring[] = {box(-1, -1, 1, 1),
                          box(-0.5f, -0.5f, 0.5f, 0.5f, true)};
  const Solid holed = PhMeshExtrude::extrude(ring, settingsOf(1, 0, 1));
  expectSound(holed);
  EXPECT_NEAR(volumeOf(holed), 3.0, 1e-5);

  const Outline crossed[] = {box(-1, -0.25f, 1, 0.25f),
                             box(-0.25f, -1, 0.25f, 1)};
  const Solid one = PhMeshExtrude::extrude(crossed, settingsOf(1, 0.1f, 3));
  expectSound(one);
  // As a plus sign that was drawn in one go.
  const Outline plus[] = {{{-1, -0.25f},
                           {-0.25f, -0.25f},
                           {-0.25f, -1},
                           {0.25f, -1},
                           {0.25f, -0.25f},
                           {1, -0.25f},
                           {1, 0.25f},
                           {0.25f, 0.25f},
                           {0.25f, 1},
                           {-0.25f, 1},
                           {-0.25f, 0.25f},
                           {-1, 0.25f}}};
  EXPECT_NEAR(volumeOf(one),
              volumeOf(PhMeshExtrude::extrude(plus, settingsOf(1, 0.1f, 3))),
              1e-4);
}

TEST(PhMeshExtrude, ABevelTakesOffTheEdgesAndNotTheSize) {
  const Outline outlines[] = {box(-1, -1, 1, 1)};
  const Solid cut = PhMeshExtrude::extrude(outlines, settingsOf(1, 0.2f, 1));
  expectSound(cut);
  // A frustum of 0.2 at either end.
  const double end = 0.2 / 3.0 * (4.0 + 2.56 + std::sqrt(4.0 * 2.56));
  EXPECT_NEAR(volumeOf(cut), 0.6 * 4.0 + 2.0 * end, 1e-5);
  const Solid round = PhMeshExtrude::extrude(outlines, settingsOf(1, 0.2f, 8));
  expectSound(round);
  EXPECT_GT(volumeOf(round), volumeOf(cut));
  EXPECT_LT(volumeOf(round), 4.0);
  float widest = 0.0f, widestFace = 0.0f, front = 0.0f;
  for (const auto &vertex : round.vertices) {
    widest = std::max(widest, vertex.position.x());
    front = std::max(front, vertex.position.z());
  }
  for (const uint32_t index : round.faces)
    widestFace = std::max(widestFace, round.vertices[index].position.x());
  EXPECT_NEAR(widest, 1.0f, 1e-6f);
  EXPECT_NEAR(widestFace, 0.8f, 1e-6f);
  EXPECT_NEAR(front, 0.5f, 1e-6f);
  // More than half the depth is not there to be taken.
  expectSound(PhMeshExtrude::extrude(outlines, settingsOf(0.2f, 0.7f, 4)));
}

TEST(PhMeshExtrude, WhatIsThinLosesLess) {
  // A hair next to something thick, a tip like a needle, a ring thinner on one
  // side than on the other, and a tooth that reaches far into the open.
  const std::vector<std::vector<Outline>> shapes = {
      {{{0, 0},
        {1, 0},
        {1, 0.49f},
        {3, 0.49f},
        {3, 0.51f},
        {1, 0.51f},
        {1, 1},
        {0, 1}}},
      {{{0, 0}, {4, 0}, {0, 0.3f}}},
      {circle(0, 0, 1, 64), circle(0.25f, 0, 0.7f, 64, true)},
      {{{0, 0}, {4, 0}, {4, 1}, {2.02f, 1}, {2, 0.05f}, {1.98f, 1}, {0, 1}}},
      {{{0, 0}, {2, 0}, {1, 0.02f}}, {{0, 1}, {2, 1}, {1, 1.5f}}},
  };
  for (const auto &outlines : shapes)
    for (const float bevel : {0.01f, 0.1f, 0.3f, 2.0f})
      for (const int steps : {1, 4}) {
        SCOPED_TRACE(testing::Message()
                     << "shape " << &outlines - shapes.data() << ", bevel "
                     << bevel << ", steps " << steps);
        const Solid solid =
            PhMeshExtrude::extrude(outlines, settingsOf(1.0f, bevel, steps));
        expectSound(solid);
        const double full =
            volumeOf(PhMeshExtrude::extrude(outlines, settingsOf(1, 0, 1)));
        EXPECT_GT(volumeOf(solid), full * 0.3);
        EXPECT_LE(volumeOf(solid), full * 1.0001);
      }
}

TEST(PhMeshExtrude, RoundThingsAreRoundAndPointsNobodySeesAreLeftOut) {
  const Outline outlines[] = {circle(0, 0, 1, 360)};
  Settings settings = settingsOf(1, 0.1f, 4);
  const Solid all = PhMeshExtrude::extrude(outlines, settings);
  expectSound(all);
  // One vertex for each point and row, and one row twice where it closes.
  settings.tolerance = 0.001f;
  const Solid fewer = PhMeshExtrude::extrude(outlines, settings);
  expectSound(fewer);
  EXPECT_LT(fewer.vertices.size() * 3, all.vertices.size());
  EXPECT_NEAR(volumeOf(fewer), volumeOf(all), 0.01);
  for (const uint32_t index : fewer.sides) {
    const auto &vertex = fewer.vertices[index];
    if (std::abs(vertex.position.z()) > 0.39f)
      continue;
    EXPECT_NEAR(vertex.normal.x(), vertex.position.x(), 0.03f);
    EXPECT_NEAR(vertex.normal.y(), vertex.position.y(), 0.03f);
  }
}

TEST(PhMeshExtrude, TextureCoordinatesAreLengths) {
  const Outline outlines[] = {box(0, 0, 2, 1)};
  const Solid solid = PhMeshExtrude::extrude(outlines, settingsOf(0.5f, 0, 1));
  float along = 0.0f, across = 0.0f;
  for (const uint32_t index : solid.sides) {
    along = std::max(along, solid.vertices[index].texCoord.x());
    across = std::max(across, solid.vertices[index].texCoord.y());
  }
  EXPECT_NEAR(along, 6.0f, 1e-5f);
  EXPECT_NEAR(across, 0.5f, 1e-5f);
  for (const uint32_t index : solid.faces) {
    const auto &vertex = solid.vertices[index];
    EXPECT_NEAR(vertex.texCoord.x(), vertex.position.x(), 1e-6f);
    EXPECT_NEAR(vertex.texCoord.y(), -vertex.position.y(), 1e-6f);
  }
}

TEST(PhMeshExtrude, NothingComesOfNothing) {
  EXPECT_TRUE(PhMeshExtrude::extrude({}, {}).vertices.empty());
  const Outline line[] = {{{0, 0}, {1, 1}}, {{0, 0}, {1, 0}, {2, 0}}};
  EXPECT_TRUE(PhMeshExtrude::extrude(line, {}).vertices.empty());
  const Outline broken[] = {{{0, 0}, {NAN, 1}, {1, 0}}};
  EXPECT_TRUE(PhMeshExtrude::extrude(broken, {}).vertices.empty());
  // Without a depth, two faces.
  const Outline flat[] = {box(0, 0, 1, 1)};
  const Solid solid = PhMeshExtrude::extrude(flat, settingsOf(0, 0.1f, 3));
  EXPECT_EQ(solid.faces.size() / 3, 4u);
  EXPECT_TRUE(solid.sides.empty());
}

// Cut along lines that end in the middle of its edges: the sides have points
// there too.
TEST(PhMeshExtrudeTest, CutFacesAreStillClosed) {
  const std::vector<Outline> shape = {box(0, 0, 4, 2),
                                      circle(1, 1, 0.4f, 24, true)};
  const std::vector<Outline> cuts = {box(0, 0, 1.3f, 2),
                                     box(1.3f, 0, 4, 0.7f),
                                     {{2, 0.7f}, {4, 1.1f}, {3.1f, 2}}};
  for (const float bevel : {0.0f, 0.05f}) {
    Settings settings;
    settings.depth = 0.5f;
    settings.bevel = bevel;
    const Solid whole = PhMeshExtrude::extrude(shape, settings);
    const Solid cut = PhMeshExtrude::extrude(shape, settings, cuts);
    EXPECT_GT(cut.faces.size(), whole.faces.size());
    EXPECT_EQ(openEdges(cut), 0) << "bevel " << bevel;
    EXPECT_EQ(turnedOver(cut), 0) << "bevel " << bevel;
    EXPECT_NEAR(volumeOf(cut), volumeOf(whole), 1e-3);
  }
}
