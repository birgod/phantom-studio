#include <core/PhGeometry.hpp>
#include <core/PhGeometryLines.hpp>
#include <core/PhGeometryModify.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhAABB.hpp>
#include <math/PhSplinePath3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

using namespace PhGeometryModify;
using Part = PhGeometryPart;
using Kind = PhGeometry::FaceKind;
namespace Lines = PhGeometryLines;

namespace {

// Straight from one to the next.
Geometry line(const std::vector<PhVector3f> &points, bool isLoop = false) {
  auto made = std::make_shared<PhGeometry>();
  std::vector<uint32_t> corners(points.size());
  for (uint32_t i = 0; i < corners.size(); ++i)
    corners[i] = i;
  const auto count = static_cast<uint32_t>(points.size());
  made->setPositions(points);
  made->setFaces(std::move(corners), {0, count},
                 {isLoop ? Kind::Loop : Kind::Line});
  return made;
}

double lengthOf(const Geometry &geometry) {
  double length = 0.0;
  for (size_t f = 0; f < geometry->faceCount(); ++f) {
    if (geometry->faceKind(f) == Kind::Polygon)
      continue;
    const auto corners = geometry->cornersOf(f);
    const size_t count =
        corners.size() - (geometry->faceKind(f) == Kind::Loop ? 0 : 1);
    for (size_t i = 0; i < count; ++i)
      length += (geometry->positions()[corners[(i + 1) % corners.size()]] -
                 geometry->positions()[corners[i]])
                    .norm();
  }
  return length;
}

// Of a closed one; below 0 it faces in.
double volumeOf(const Geometry &geometry) {
  const auto mesh = toMesh(geometry);
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh->indexData().data());
  const auto vertices = mesh->vertices();
  double volume = 0.0;
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    const auto at = [&](uint32_t k) {
      return vertices[indices[i + k]].position.toEigen().cast<double>().eval();
    };
    volume += at(0).dot(at(1).cross(at(2))) / 6.0;
  }
  return volume;
}

double areaOf(const Geometry &geometry) {
  double area = 0.0;
  for (const float each : facingOf(*geometry).areas)
    area += each;
  return area;
}

PhAABB boundsOf(const Geometry &geometry) {
  PhAABB bounds;
  for (const PhVector3f &at : geometry->positions())
    bounds.expand(at);
  return bounds;
}

// Of a circle of radius 1 that has so many sides.
double roundArea(int sides) {
  return 0.5 * sides * std::sin(2.0 * std::numbers::pi / sides);
}

} // namespace

TEST(PhGeometryLines, ACurveGoesThroughThePointsOfASpline) {
  PhSplineShape3d shape;
  for (const PhVector3f &at :
       {PhVector3f(0, 0, 0), PhVector3f(1, 1, 0), PhVector3f(2, 0, 0)})
    shape.points.push_back({.position = at});
  shape.points[1].size = 2.0f;

  const Geometry made = Lines::curve(shape, 0.05f);
  ASSERT_EQ(made->faceCount(), 1u);
  EXPECT_EQ(made->faceKind(0), Kind::Line);
  EXPECT_GT(lengthOf(made), 2.0 * std::numbers::sqrt2 - 1e-3);
  for (const auto &point : shape.points) {
    float nearest = 1e9f;
    for (const PhVector3f &at : made->positions())
      nearest = std::min(nearest, (at - point.position).norm());
    EXPECT_LT(nearest, 0.03f);
  }
  const auto *along = made->find<float>(Part::Points, "along");
  ASSERT_TRUE(along);
  EXPECT_FLOAT_EQ(along->front(), 0.0f);
  EXPECT_FLOAT_EQ(along->back(), 1.0f);
  EXPECT_TRUE(std::is_sorted(along->begin(), along->end()));
  const auto *size = made->find<float>(Part::Points, "size");
  ASSERT_TRUE(size);
  EXPECT_NEAR(*std::max_element(size->begin(), size->end()), 2.0f, 0.05f);

  shape.closed = true;
  EXPECT_EQ(Lines::curve(shape, 0.05f)->faceKind(0), Kind::Loop);
  shape.points.resize(1);
  EXPECT_TRUE(Lines::curve(shape, 0.05f)->isEmpty());
}

TEST(PhGeometryLines, ResampleSpreadsPointsEvenly) {
  const Geometry from = line({{0, 0, 0}, {1, 0, 0}, {1, 0, 3}});
  const Geometry counted = Lines::resample(from, {.count = 5});
  ASSERT_EQ(counted->pointCount(), 5u);
  const auto at = counted->positions();
  EXPECT_LT((at[0] - PhVector3f(0, 0, 0)).norm(), 1e-5f);
  EXPECT_LT((at[1] - PhVector3f(1, 0, 0)).norm(), 1e-5f);
  EXPECT_LT((at[2] - PhVector3f(1, 0, 1)).norm(), 1e-5f);
  EXPECT_LT((at[4] - PhVector3f(1, 0, 3)).norm(), 1e-5f);

  EXPECT_EQ(Lines::resample(from, {.spacing = 0.5f})->pointCount(), 9u);

  // A loop has no point twice.
  const Geometry ring = Lines::resample(
      line({{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}, true), {.count = 8});
  EXPECT_EQ(ring->pointCount(), 8u);
  EXPECT_NEAR(lengthOf(ring), 4.0, 1e-5);
}

TEST(PhGeometryLines, CarveLeavesAPart) {
  const Geometry from = line({{0, 0, 0}, {1, 0, 0}, {4, 0, 0}});
  const Geometry part = Lines::carve(from, 0.125f, 0.5f);
  EXPECT_NEAR(lengthOf(part), 1.5, 1e-5);
  EXPECT_NEAR(boundsOf(part).min.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(boundsOf(part).max.x(), 2.0f, 1e-5f);
  EXPECT_NEAR(lengthOf(Lines::carve(from, 0.0f, 1.0f)), 4.0, 1e-5);
  EXPECT_NEAR(lengthOf(Lines::carve(from, 0.5f, 0.5f)), 0.0, 1e-5);
}

TEST(PhGeometryLines, ASweepIsAClosedTube) {
  // Whichever way it goes, its outside is out.
  for (const PhVector3f &end : {PhVector3f(0, 2, 0), PhVector3f(0, -2, 0),
                                PhVector3f(0, 0, 2), PhVector3f(2, 0, 0)}) {
    const Geometry tube = Lines::sweep(line({{0, 0, 0}, end}), nullptr,
                                       {.radius = 0.5f, .sides = 24});
    EXPECT_NEAR(volumeOf(tube), 2.0 * 0.25 * roundArea(24), 1e-4);
  }
  // A ring has no ends.
  std::vector<PhVector3f> round;
  for (int i = 0; i < 64; ++i) {
    const float angle = 2.0f * std::numbers::pi_v<float> * i / 64;
    round.push_back({std::cos(angle), 0.0f, std::sin(angle)});
  }
  const Geometry ring =
      Lines::sweep(line(round, true), nullptr, {.radius = 0.2f, .sides = 24});
  EXPECT_NEAR(volumeOf(ring), 2.0 * std::numbers::pi * std::numbers::pi * 0.04,
              0.02);
}

TEST(PhGeometryLines, ASweepIsAsLargeAsItsPoints) {
  auto from = std::make_shared<PhGeometry>(*line({{0, 0, 0}, {0, 3, 0}}));
  ASSERT_TRUE(
      from->setColumn(Part::Points, "size", std::vector<float>{1.0f, 0.0f}));
  const Geometry cone =
      Lines::sweep(from, nullptr, {.radius = 1.0f, .sides = 32});
  EXPECT_NEAR(volumeOf(cone), roundArea(32), 1e-3);
}

TEST(PhGeometryLines, ASweepTakesAnyOutline) {
  const Geometry beam =
      Lines::sweep(line({{0, 0, 0}, {0, 0, 2}}), grid(0.5f, 0.25f, 1, 1), {});
  EXPECT_NEAR(volumeOf(beam), 2.0 * 0.5 * 0.25, 1e-4);
}

TEST(PhGeometryLines, ASpinIsRound) {
  // A square beside the axis: a ring with corners.
  const std::vector<PhVector3f> square{
      {1, 0, 0}, {2, 0, 0}, {2, 1, 0}, {1, 1, 0}};
  for (const bool isBack : {false, true}) {
    auto points = square;
    if (isBack)
      std::reverse(points.begin(), points.end());
    const Geometry ring = Lines::spin(line(points, true), {.steps = 48});
    EXPECT_NEAR(std::abs(volumeOf(ring)), 3.0 * roundArea(48), 1e-3);
  }
  // Half an outline from the axis to the axis is closed.
  const Geometry cone =
      Lines::spin(line({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}), {.steps = 48});
  EXPECT_NEAR(volumeOf(cone), roundArea(48) / 3.0, 1e-3) << "and faces out";

  const Geometry screw =
      Lines::spin(line({{1, 0, 0}, {1, 0.1f, 0}}),
                  {.steps = 96, .angle = 720.0f, .rise = 2.0f});
  EXPECT_NEAR(boundsOf(screw).max.y(), 2.1f, 1e-4f);
}

TEST(PhGeometryLines, FacesAndLinesComeOfEachOther) {
  const Geometry square =
      line({{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}, true);
  const Geometry face = Lines::fill(square);
  ASSERT_EQ(face->faceCount(), 1u);
  EXPECT_FALSE(face->hasLines());
  EXPECT_NEAR(areaOf(face), 1.0, 1e-5);

  const Geometry border = Lines::edges(face, Lines::EdgeKind::Border, 0.0f);
  ASSERT_EQ(border->faceCount(), 1u);
  EXPECT_EQ(border->faceKind(0), Kind::Loop);
  EXPECT_NEAR(lengthOf(border), 4.0, 1e-5);

  const Geometry box =
      fromMesh(*PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), true);
  EXPECT_NEAR(lengthOf(Lines::edges(box, Lines::EdgeKind::All, 0.0f)), 12.0,
              1e-4);
  EXPECT_NEAR(lengthOf(Lines::edges(box, Lines::EdgeKind::Sharp, 30.0f)), 12.0,
              1e-4);
  EXPECT_NEAR(lengthOf(Lines::edges(box, Lines::EdgeKind::Sharp, 100.0f)), 0.0,
              1e-4);
  EXPECT_TRUE(Lines::edges(box, Lines::EdgeKind::Border, 0.0f)->isEmpty());
}

TEST(PhGeometryLines, FacesStayWhereLinesChange) {
  const Geometry box =
      fromMesh(*PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1), true);
  const Geometry both =
      merge(std::array<Geometry, 2>{box, line({{0, 0, 0}, {4, 0, 0}})});
  const Geometry half = Lines::carve(both, 0.0f, 0.5f);
  EXPECT_EQ(half->faceCount(), 7u);
  EXPECT_NEAR(areaOf(half), 6.0, 1e-4);
  EXPECT_NEAR(lengthOf(half), 2.0, 1e-5);
}

TEST(PhGeometryLines, APathIsTheShortest) {
  // A sheet of 4 by 4: from one corner to the other along the edges.
  const Geometry sheet = grid(4.0f, 4.0f, 4, 4);
  std::vector<char> from(sheet->pointCount(), 0), to = from;
  for (size_t p = 0; p < from.size(); ++p) {
    const PhVector3f &at = sheet->positions()[p];
    from[p] = at.x() < -1.9f && at.z() < -1.9f;
    to[p] = at.x() > 1.9f && at.z() > 1.9f;
  }
  int lost = -1;
  const Geometry way = Lines::paths(sheet, from, to, &lost);
  ASSERT_EQ(way->faceCount(), 1u);
  EXPECT_EQ(lost, 0);
  EXPECT_NEAR(lengthOf(way), 8.0, 1e-4);
  const auto *along = way->find<float>(Part::Points, "along");
  ASSERT_TRUE(along);
  EXPECT_FLOAT_EQ(along->front(), 0.0f);
  EXPECT_FLOAT_EQ(along->back(), 1.0f);

  // To another part there is none.
  const Geometry two =
      merge(std::array<Geometry, 2>{sheet, line({{9, 0, 0}, {10, 0, 0}})});
  from.resize(two->pointCount(), 0);
  to.assign(two->pointCount(), 0);
  to.back() = 1;
  EXPECT_TRUE(Lines::paths(two, from, to, &lost)->isEmpty());
  EXPECT_EQ(lost, 1);
}

TEST(PhGeometryLines, GrowsByItsRules) {
  // Koch's curve: each step becomes four of them.
  auto grown = Lines::grow({.start = "F",
                            .rules = "F = F+F--F+F",
                            .times = 3,
                            .length = 1.0f,
                            .angle = 60.0f});
  ASSERT_TRUE(grown.geometry) << grown.error;
  EXPECT_EQ(grown.geometry->faceCount(), 1u);
  EXPECT_NEAR(lengthOf(grown.geometry), 64.0, 1e-3);
  EXPECT_LT((grown.geometry->positions().back() - PhVector3f(0, 27, 0)).norm(),
            1e-2f);

  // A branch begins where it leaves, and what follows goes on from there.
  grown = Lines::grow(
      {.start = "F[+!FL]F", .length = 1.0f, .angle = 90.0f, .thinner = 0.5f});
  ASSERT_EQ(grown.geometry->faceCount(), 2u);
  EXPECT_NEAR(lengthOf(grown.geometry), 3.0, 1e-5);
  EXPECT_NEAR(boundsOf(grown.geometry).max.y(), 2.0f, 1e-5f);
  EXPECT_NEAR(boundsOf(grown.geometry).min.x(), -1.0f, 1e-5f);
  const auto *leaf = grown.geometry->find<float>(Part::Points, "leaf");
  const auto *size = grown.geometry->find<float>(Part::Points, "size");
  const auto *branch = grown.geometry->find<int32_t>(Part::Points, "branch");
  ASSERT_TRUE(leaf && size && branch);
  size_t leaves = 0;
  for (size_t p = 0; p < leaf->size(); ++p) {
    leaves += (*leaf)[p] > 0.5f;
    EXPECT_FLOAT_EQ((*size)[p], (*branch)[p] == 0 ? 1.0f : 0.5f);
  }
  EXPECT_EQ(leaves, 1u);

  EXPECT_FALSE(Lines::grow({.rules = "F -> FF"}).error.empty());
  const auto much = Lines::grow({.rules = "F = FFFFFFFF", .times = 30});
  EXPECT_TRUE(much.isCutShort);
  EXPECT_TRUE(much.geometry);
}
