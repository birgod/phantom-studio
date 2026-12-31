#include <core/PhVectorPicture.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <random>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

// A drawing of shapes over each other: as a surface of triangles side by side,
// and as a solid.
namespace {

using PhOutlines::Outline;

Outline box(float x0, float y0, float x1, float y1) {
  return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}
PhVectorPicture::Shape filled(std::vector<Outline> outlines, PhColor color) {
  PhVectorPicture::Shape shape;
  shape.outlines = PhOutlines::enclosed(outlines);
  shape.paint.color = color;
  return shape;
}
PhVectorPaint fade(PhColor from, PhColor to) {
  PhVectorPaint paint;
  paint.kind = PhVectorPaint::Kind::Linear;
  paint.stops = {{0.0f, from}, {1.0f, to}};
  return paint;
}

const PhColor kRed(1.0f, 0.0f, 0.0f), kGreen(0.0f, 1.0f, 0.0f),
    kBlue(0.0f, 0.0f, 1.0f);

// The shapes of the triangles at a place, in their order.
std::vector<uint32_t> at(const PhVectorPicture::Surface &surface,
                         PhVector2f place) {
  std::vector<uint32_t> found;
  for (size_t i = 0; i < surface.indices.size(); i += 3) {
    int left = 0, right = 0;
    for (int k = 0; k < 3; ++k) {
      const PhVector2f &a = surface.points[surface.indices[i + k]],
                       &b = surface.points[surface.indices[i + (k + 1) % 3]];
      const float side = (b.x() - a.x()) * (place.y() - a.y()) -
                         (b.y() - a.y()) * (place.x() - a.x());
      left += side >= 0.0f;
      right += side <= 0.0f;
    }
    if (left == 3 || right == 3)
      found.push_back(surface.shapes[i / 3]);
  }
  return found;
}

int openEdges(const PhMeshExtrude::Solid &solid) {
  using Point = std::tuple<long, long, long>;
  std::map<std::pair<Point, Point>, int> edges;
  const auto place = [&](uint32_t index) {
    const PhVector3f &p = solid.vertices[index].position;
    return Point{std::lround(p.x() * 1e5), std::lround(p.y() * 1e5),
                 std::lround(p.z() * 1e5)};
  };
  std::vector<uint32_t> all = solid.faces;
  all.insert(all.end(), solid.sides.begin(), solid.sides.end());
  for (size_t i = 0; i < all.size(); i += 3)
    for (int k = 0; k < 3; ++k) {
      const Point a = place(all[i + k]), b = place(all[i + (k + 1) % 3]);
      if (a == b)
        continue;
      ++edges[{a, b}];
      --edges[{b, a}];
    }
  return static_cast<int>(std::ranges::count_if(
      edges, [](const auto &edge) { return edge.second != 0; }));
}

} // namespace

TEST(PhVectorPictureTest, OnlyTheTopmostShapeIsThere) {
  PhVectorPicture picture;
  picture.size = {4, 4};
  picture.shapes = {filled({box(0, 0, 3, 3)}, kRed),
                    filled({box(1, 1, 4, 4)}, kGreen)};
  const auto surface = picture.surface();
  EXPECT_EQ(at(surface, {0.5f, 0.6f}), std::vector<uint32_t>{0});
  EXPECT_EQ(at(surface, {2.0f, 2.1f}), std::vector<uint32_t>{1});
  EXPECT_TRUE(at(surface, {0.5f, 3.6f}).empty());
}

TEST(PhVectorPictureTest, WhatIsSeenThroughAnotherIsUnderIt) {
  PhVectorPicture picture;
  picture.size = {4, 4};
  picture.shapes = {filled({box(0, 0, 4, 4)}, kBlue),
                    filled({box(0, 0, 3, 3)}, kRed),
                    filled({box(1, 1, 4, 4)}, PhColor{0.0f, 1.0f, 0.0f, 0.5f})};
  const auto surface = picture.surface();
  EXPECT_EQ(at(surface, {2.0f, 2.1f}), (std::vector<uint32_t>{1, 2}))
      << "the red one hides the blue";
  EXPECT_EQ(at(surface, {3.5f, 3.6f}), (std::vector<uint32_t>{0, 2}));
}

// Whatever the drawing, a place has the colour of the last shape over it.
TEST(PhVectorPictureTest, IsWhatPaintingOneAfterTheOtherGives) {
  std::mt19937 random(7);
  // On a coarse grid, so that edges and corners lie on each other all the time.
  std::uniform_int_distribution<int> cell(0, 12), kind(0, 2);
  std::uniform_real_distribution<float> any(0.0f, 12.0f);
  int wrong = 0;
  for (int round = 0; round < 40; ++round) {
    PhVectorPicture picture;
    picture.size = {12, 12};
    for (int i = 0; i < 14; ++i) {
      const auto point = [&] {
        return PhVector2f{static_cast<float>(cell(random)),
                          static_cast<float>(cell(random))};
      };
      std::vector<Outline> outlines;
      if (kind(random) == 0) {
        PhOutlines::Pen pen;
        pen.width = 0.7f;
        const std::vector<PhVector2f> line = {point(), point(), point()};
        outlines = PhOutlines::stroke(line, false, pen);
      } else {
        outlines = {{point(), point(), point(), point()}};
      }
      picture.shapes.push_back(filled(outlines, kRed));
    }
    const auto surface = picture.surface();
    std::vector<PhOutlines::Inside> insides;
    for (const auto &shape : picture.shapes)
      insides.emplace_back(shape.outlines);
    for (int i = 0; i < 150; ++i) {
      const PhVector2f place{any(random), any(random)};
      std::vector<uint32_t> expected;
      for (uint32_t s = 0; s < insides.size(); ++s)
        if (insides[s].contains(place))
          expected = {s};
      wrong += at(surface, place) != expected;
    }
  }
  // Of 6000: one may lie right on an edge.
  EXPECT_LE(wrong, 2);
}

TEST(PhVectorPictureTest, AGradientGoesOnAsItsSpreadSays) {
  PhVectorPaint paint = fade(kRed, kBlue);
  EXPECT_NEAR(paint.colorAt({0.25f, 9.0f}).r, 0.75f, 1e-5f);
  EXPECT_NEAR(paint.colorAt({1.25f, 0.0f}).b, 1.0f, 1e-5f);
  paint.spread = PhVectorPaint::Spread::Reflect;
  EXPECT_NEAR(paint.colorAt({1.25f, 0.0f}).b, 0.75f, 1e-5f);
  EXPECT_NEAR(paint.colorAt({-0.25f, 0.0f}).b, 0.25f, 1e-5f);
  paint.spread = PhVectorPaint::Spread::Repeat;
  EXPECT_NEAR(paint.colorAt({1.25f, 0.0f}).b, 0.25f, 1e-5f);
  paint.kind = PhVectorPaint::Kind::Radial;
  EXPECT_NEAR(paint.colorAt({0.3f, 0.4f}).b, 0.5f, 1e-5f);

  // Its colours are moved on, and come round again where they go on.
  paint = fade(kRed, kBlue);
  paint.offset = 0.5f;
  EXPECT_NEAR(paint.colorAt({0.25f, 0.0f}).b, 0.0f, 1e-5f);
  EXPECT_NEAR(paint.colorAt({0.75f, 0.0f}).b, 0.25f, 1e-5f);
  EXPECT_NEAR(paint.colorAt({3.0f, 0.0f}).b, 1.0f, 1e-5f);
  paint.spread = PhVectorPaint::Spread::Reflect;
  EXPECT_NEAR(paint.colorAt({0.25f, 0.0f}).b, 0.25f, 1e-5f);
  paint.offset = -199.5f;
  EXPECT_NEAR(paint.colorAt({0.25f, 0.0f}).b, 0.25f, 1e-5f);
  paint.spread = PhVectorPaint::Spread::Repeat;
  EXPECT_NEAR(paint.colorAt({0.25f, 0.0f}).b, 0.75f, 1e-5f);
  paint.kind = PhVectorPaint::Kind::Angular;
  paint.spread = PhVectorPaint::Spread::Pad;
  EXPECT_NEAR(paint.colorAt({0.0f, 1.0f}).b, 0.75f, 1e-5f);
  EXPECT_NEAR(paint.colorAt({0.0f, -1.0f}).b, 0.25f, 1e-5f);

  // From a place off its middle to the rim, whichever way.
  paint = fade(kRed, kBlue);
  paint.kind = PhVectorPaint::Kind::Radial;
  paint.spread = PhVectorPaint::Spread::Pad;
  EXPECT_FALSE(paint.isOffCentre());
  paint.focal = {0.5f, 0.0f};
  EXPECT_TRUE(paint.isOffCentre());
  EXPECT_NEAR(paint.alongAt({0.5f, 0.0f}), 0.0f, 1e-5f);
  EXPECT_NEAR(paint.alongAt({0.75f, 0.0f}), 0.5f, 1e-5f);
  EXPECT_NEAR(paint.alongAt({-0.25f, 0.0f}), 0.5f, 1e-5f);
  for (const PhVector2f &rim : {PhVector2f(1.0f, 0.0f), PhVector2f(-0.6f, 0.8f),
                                PhVector2f(0.0f, -1.0f)})
    EXPECT_NEAR(paint.alongAt(rim), 1.0f, 1e-5f);
  // One outside is held in.
  paint.focal = {0.0f, 3.0f};
  EXPECT_NEAR(paint.alongAt({0.0f, 0.99f}), 0.0f, 1e-3f);
  // From a circle, on whose inside there is the first colour.
  paint.focal = {0.0f, 0.0f};
  paint.focalRadius = 0.5f;
  EXPECT_NEAR(paint.alongAt({0.5f, 0.0f}), 0.0f, 1e-5f);
  EXPECT_NEAR(paint.alongAt({0.0f, 0.75f}), 0.5f, 1e-5f);

  paint.kind = PhVectorPaint::Kind::Angular;
  EXPECT_FALSE(paint.isOffCentre());
  EXPECT_NEAR(paint.alongAt({2.0f, 0.0f}), 0.0f, 1e-5f);
  EXPECT_NEAR(paint.alongAt({0.0f, 0.1f}), 0.25f, 1e-5f);
  EXPECT_NEAR(paint.alongAt({-1.0f, -1.0f}), 0.625f, 1e-5f);
}

TEST(PhVectorPictureTest, AsASolidItIsClosedAndColoured) {
  PhVectorPicture picture;
  picture.size = {4, 2};
  picture.shapes = {filled({box(0, 0, 3, 2)}, kRed),
                    filled({box(1, 0.5f, 4, 1.5f)}, kGreen)};
  PhMeshExtrude::Settings how;
  how.depth = 0.2f;
  how.bevel = 0.02f;
  const auto solid = picture.solid(0.5f, how, {});
  ASSERT_FALSE(solid.faces.empty());
  EXPECT_EQ(openEdges(solid), 0);
  float least = 9.0f, most = -9.0f;
  int red = 0, green = 0, neither = 0;
  for (const uint32_t index : solid.faces) {
    const auto &vertex = solid.vertices[index];
    least = std::min(least, vertex.position.x());
    most = std::max(most, vertex.position.x());
    const auto &c = vertex.color;
    if (c.r > 0.99f && c.g < 0.01f)
      ++red;
    else if (c.g > 0.99f && c.r < 0.01f)
      ++green;
    else
      ++neither;
  }
  EXPECT_GT(red, 0);
  EXPECT_GT(green, 0);
  EXPECT_EQ(neither, 0) << "nothing runs from one shape into the next";
  EXPECT_NEAR(least, -0.98f, 1e-4f) << "its middle at the origin";
  EXPECT_NEAR(most, 0.98f, 1e-4f);

  // The sides as the shape they are at, up to where the next begins.
  EXPECT_FALSE(solid.sides.empty());
  for (size_t i = 0; i < solid.sides.size(); i += 3) {
    const PhColor first = solid.vertices[solid.sides[i]].color;
    EXPECT_TRUE(first == kRed || first == kGreen);
    for (int k = 1; k < 3; ++k)
      EXPECT_TRUE(solid.vertices[solid.sides[i + k]].color == first);
  }

  const auto white = picture.solid(0.5f, how, {.faces = false, .sides = false});
  for (const auto &vertex : white.vertices)
    ASSERT_NEAR(vertex.color.r + vertex.color.g + vertex.color.b, 3.0f, 1e-5f);
}

TEST(PhVectorPictureTest, ASolidsColoursAreLightOrSignal) {
  PhVectorPicture picture;
  picture.size = {1, 1};
  picture.shapes = {filled({box(0, 0, 1, 1)}, PhColor{0.5f, 0.5f, 0.5f, 1.0f})};
  const PhMeshExtrude::Settings how;
  const auto light = picture.solid(1.0f, how, {.linear = true});
  const auto signal = picture.solid(1.0f, how, {.linear = false});
  EXPECT_NEAR(light.vertices[light.faces[0]].color.r, std::pow(0.5f, 2.2f),
              0.01f);
  EXPECT_NEAR(signal.vertices[signal.faces[0]].color.r, 0.5f, 1e-4f);
}

// A drop shadow is a shape too.
TEST(PhVectorPictureTest, AShadowIsNoPartOfTheSolid) {
  PhVectorPicture picture;
  picture.size = {4, 4};
  picture.shapes = {filled({box(0, 0, 4, 4)}, PhColor{0.0f, 0.0f, 0.0f, 0.2f}),
                    filled({box(1, 1, 3, 3)}, kRed),
                    filled({box(2, 0, 4, 4)}, PhColor{0.0f, 0.0f, 0.0f, 0.2f})};
  const PhMeshExtrude::Settings how;
  const auto solid = picture.solid(1.0f, how, {});
  float most = 0.0f, least = 1.0f;
  for (const auto &vertex : solid.vertices) {
    most = std::max(most, std::abs(vertex.position.x()));
    least = std::min(least, vertex.color.r);
  }
  EXPECT_NEAR(most, 1.0f, 1e-4f);
  EXPECT_NEAR(least, std::pow(0.8f, 2.2f), 0.01f) << "but it darkens it";
  picture.shapes.resize(1);
  EXPECT_FALSE(picture.solid(1.0f, how, {}).faces.empty());
}
