#include <core/PhGeometry.hpp>
#include <core/PhGeometryModify.hpp>
#include <core/PhGeometryNear.hpp>
#include <core/PhGeometryRebuild.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhMeshRebuild.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhAABB.hpp>
#include <math/PhNoise.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using namespace PhGeometryModify;
using Part = PhGeometryPart;
namespace Rebuild = PhGeometryRebuild;

namespace {

Geometry box(float size = 1.0f) {
  return fromMesh(*PhPrimitiveMesh3d::makeBoxGeometry(size, size, size), true);
}

// Of a closed one, by what is under each triangle; below 0 it faces in.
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

// How far the normals of a mesh are from the way its triangles face, at most.
float worstNormal(const Geometry &geometry) {
  const auto mesh = toMesh(geometry);
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh->indexData().data());
  const auto vertices = mesh->vertices();
  float least = 1.0f;
  for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
    const auto &a = vertices[indices[i]], &b = vertices[indices[i + 1]],
               &c = vertices[indices[i + 2]];
    const Eigen::Vector3f facing =
        (b.position - a.position)
            .toEigen()
            .cross((c.position - a.position).toEigen())
            .normalized();
    for (const auto *each : {&a, &b, &c})
      least = std::min(least, facing.dot(each->normal.toEigen()));
  }
  return least;
}

PhAABB boundsOf(const Geometry &geometry) {
  PhAABB bounds;
  for (const PhVector3f &at : geometry->positions())
    bounds.expand(at);
  return bounds;
}

// With a number on each of a part, by which it is.
Geometry numbered(const Geometry &geometry, Part part, const char *name) {
  std::vector<int32_t> numbers(geometry->count(part));
  for (size_t i = 0; i < numbers.size(); ++i)
    numbers[i] = static_cast<int32_t>(i);
  auto made = std::make_shared<PhGeometry>(*geometry);
  EXPECT_TRUE(made->setColumn(part, name, std::move(numbers)));
  return made;
}

// Some of its faces the other way round.
Geometry turned(const Geometry &geometry, const std::set<size_t> &which) {
  std::vector<uint32_t> corners(geometry->corners().begin(),
                                geometry->corners().end());
  for (const size_t face : which)
    std::reverse(corners.begin() + geometry->starts()[face],
                 corners.begin() + geometry->starts()[face + 1]);
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(
      {geometry->positions().begin(), geometry->positions().end()});
  made->setFaces(std::move(corners),
                 {geometry->starts().begin(), geometry->starts().end()});
  return made;
}

} // namespace

// ── Subdivide ────────────────────────────────────────────────────────────────

TEST(PhGeometryRebuild, ACubeIsDividedAsCatmullAndClarkHaveIt) {
  int reached = 0;
  const auto made = Rebuild::subdivide(box(), {.levels = 1}, &reached);
  EXPECT_EQ(reached, 1);
  ASSERT_EQ(made->pointCount(), 26u); // 8 points, 12 edges, 6 faces
  EXPECT_EQ(made->faceCount(), 24u);
  for (size_t p = 0; p < 26; ++p) {
    const PhVector3f at(made->positions()[p].cwiseAbs());
    if (p < 8)
      EXPECT_LT((at - PhVector3f(1, 1, 1) * (5.0f / 18.0f)).length(), 1e-6f);
    else if (p < 20)
      EXPECT_NEAR(at.maxCoeff(), 0.375f, 1e-6f);
    else
      EXPECT_NEAR(at.maxCoeff(), 0.5f, 1e-6f);
  }
  // Further on it is round, and still faces out all over.
  const auto fine = Rebuild::subdivide(box(), {.levels = 4});
  EXPECT_EQ(fine->faceCount(), 6u * 256u);
  EXPECT_GT(volumeOf(fine), 0.3);
  EXPECT_GT(worstNormal(fine), 0.99f);
}

TEST(PhGeometryRebuild, AnEdgeThatIsKeptStaysOneAtEveryLevel) {
  for (const auto &how : {Rebuild::Subdivide{.levels = 3, .crease = 30.0f},
                          Rebuild::Subdivide{.levels = 3, .round = false}}) {
    const auto made = Rebuild::subdivide(box(), how);
    EXPECT_EQ(made->faceCount(), 6u * 64u);
    EXPECT_NEAR(volumeOf(made), 1.0, 1e-5);
    EXPECT_NEAR(areaOf(made), 6.0, 1e-4);
    EXPECT_GT(worstNormal(made), 0.9999f);
  }
  // The border of a sheet, too, with its corners.
  const auto sheet = Rebuild::subdivide(grid(2, 2, 2, 2), {.levels = 2});
  EXPECT_NEAR(areaOf(sheet), 4.0, 1e-5);
}

TEST(PhGeometryRebuild, WhatIsDividedKeepsItsValues) {
  auto from = std::make_shared<PhGeometry>(
      *numbered(grid(1, 1, 1, 1), Part::Faces, "which"));
  from->setColumn(Part::Points, "heat", std::vector<float>{0, 1, 2, 3});
  from->setColumn(Part::Points, "name",
                  std::vector<std::string>{"a", "b", "c", "d"});
  const auto made = Rebuild::subdivide(from, {.levels = 1, .round = false});
  const auto *heat = made->find<float>(Part::Points, "heat");
  ASSERT_TRUE(heat);
  EXPECT_EQ((*heat)[3], 3.0f);
  EXPECT_NEAR(heat->back(), 1.5f, 1e-6f) << "the middle";
  ASSERT_TRUE(made->find<std::string>(Part::Points, "name"));
  ASSERT_TRUE(made->find<int32_t>(Part::Faces, "which"));
  ASSERT_TRUE(made->find<PhVector2f>(Part::Corners, "uv"));
  // A line beside it is as it was.
  const std::array<Geometry, 2> both{from, line({0, 0, 0}, {0, 1, 0}, 3)};
  const auto withLine = Rebuild::subdivide(merge(both), {.levels = 2});
  EXPECT_EQ(withLine->faceCount(), 17u);
  EXPECT_EQ(withLine->cornersOf(16).size(), 3u);
}

TEST(PhGeometryRebuild, StopsBeforeThereIsTooMuch) {
  int reached = 0;
  Rebuild::subdivide(box(), {.levels = 7, .mostFaces = 1000}, &reached);
  EXPECT_EQ(reached, 3) << "24, 96, 384 and 1536 corners";
}

// ── Normals ──────────────────────────────────────────────────────────────────

TEST(PhGeometryRebuild, FacesTurnToAgree) {
  const auto mixed = turned(box(), {1, 4});
  Rebuild::Shading shading;
  const auto out =
      Rebuild::shade(mixed, 30.0f, Rebuild::Facing::Outward, &shading);
  EXPECT_EQ(shading.turned, 2u);
  EXPECT_EQ(shading.hard, 12u);
  EXPECT_NEAR(volumeOf(out), 1.0, 1e-5);
  EXPECT_GT(worstNormal(out), 0.9999f);
  EXPECT_NEAR(volumeOf(Rebuild::shade(mixed, 30, Rebuild::Facing::Inward)),
              -1.0, 1e-5);
  // A sheet keeps the side most of it is on.
  const auto sheet = Rebuild::shade(turned(grid(1, 1, 3, 3), {4}), 30.0f,
                                    Rebuild::Facing::Outward);
  for (const PhVector3f &normal : facingOf(*sheet).normals)
    EXPECT_GT(normal.y(), 0.99f);
}

TEST(PhGeometryRebuild, ItIsRoundUpToWhatBendsMore) {
  const auto tube =
      fromMesh(*PhPrimitiveMesh3d::makeCylinderGeometry(0.5f, 1.0f, 32), true);
  Rebuild::Shading shading;
  const auto made =
      Rebuild::shade(tube, 30.0f, Rebuild::Facing::Keep, &shading);
  EXPECT_EQ(shading.hard, 64u) << "the two rims";
  const auto *normals = made->find<PhVector3f>(Part::Corners, "normal");
  ASSERT_TRUE(normals);
  for (size_t c = 0; c < normals->size(); ++c) {
    const PhVector3f &at = made->positions()[made->corners()[c]],
                     &normal = (*normals)[c];
    if (std::abs(normal.y()) > 0.5f)
      EXPECT_GT(std::abs(normal.y()), 0.9999f);
    else
      EXPECT_GT(normal.dot(PhVector3f(at.x(), 0, at.z()).normalized()), 0.999f);
  }
  Rebuild::shade(tube, 0.0f, Rebuild::Facing::Keep, &shading);
  EXPECT_EQ(shading.hard, 96u);
}

// ── Smooth, move ─────────────────────────────────────────────────────────────

TEST(PhGeometryRebuild, SmallBumpsGoAndTheBorderStays) {
  const auto flat = grid(2, 2, 20, 20);
  std::vector<PhVector3f> places(flat->positions().begin(),
                                 flat->positions().end());
  for (size_t p = 0; p < places.size(); ++p)
    places[p].y() = p % 2 ? 0.05f : -0.05f;
  const auto rough = moved(flat, places);
  const auto made = Rebuild::smooth(rough, {.times = 20});
  for (size_t p = 0; p < places.size(); ++p) {
    const PhVector3f &at = made->positions()[p];
    if (std::abs(places[p].x()) > 0.99f || std::abs(places[p].z()) > 0.99f)
      EXPECT_EQ(at, places[p]);
    else if (places[p].cwiseAbs().maxCoeff() < 0.75f)
      EXPECT_LT(std::abs(at.y()), 0.02f);
  }
  // Only where it is asked for.
  std::vector<float> much(places.size(), 0.0f);
  much[200] = 1.0f;
  const auto one = Rebuild::smooth(rough, {.times = 1, .much = much});
  for (size_t p = 0; p < places.size(); ++p)
    EXPECT_EQ(one->positions()[p] == places[p], p != 200) << p;
  // A line has two ends.
  auto wire = line({0, 0, 0}, {1, 0, 0}, 5);
  std::vector<PhVector3f> bent(wire->positions().begin(),
                               wire->positions().end());
  bent[2].y() = 1.0f;
  wire = Rebuild::smooth(moved(wire, bent), {.times = 5, .keepVolume = false});
  EXPECT_EQ(wire->positions()[0], bent[0]);
  EXPECT_EQ(wire->positions()[4], bent[4]);
  EXPECT_LT(wire->positions()[2].y(), 0.6f);
}

TEST(PhGeometryRebuild, ATwistTurnsWhatIsAbove) {
  const auto tower = Rebuild::subdivide(
      transform(box(), PhMatrix4f::Identity()), {.levels = 3, .round = false});
  const auto to = PhMeshModify::deforming({.angle = 90.0f}, boundsOf(tower));
  ASSERT_TRUE(to);
  const auto made = Rebuild::move(tower, to);
  EXPECT_NEAR(volumeOf(made), 1.0, 0.05);
  EXPECT_GT(worstNormal(made), 0.9f);
  EXPECT_FALSE(PhMeshModify::deforming({}, boundsOf(grid(1, 1, 1, 1))));
  EXPECT_EQ(Rebuild::move(tower, {}), tower);
}

TEST(PhGeometryRebuild, WhatHangsTogetherHasOneNumber) {
  std::vector<Geometry> all;
  for (int i = 0; i < 3; ++i) {
    PhMatrix4f place = PhMatrix4f::Identity();
    place(0, 3) = 2.0f * float(i);
    all.push_back(transform(box(), place));
  }
  int count = 0;
  const auto made = Rebuild::number(merge(all), "piece", &count);
  EXPECT_EQ(count, 3);
  const auto *faces = made->find<int32_t>(Part::Faces, "piece");
  const auto *points = made->find<int32_t>(Part::Points, "piece");
  ASSERT_TRUE(faces && points);
  for (size_t f = 0; f < 18; ++f)
    EXPECT_EQ((*faces)[f], int(f / 6));
  for (size_t p = 0; p < 24; ++p)
    EXPECT_EQ((*points)[p], int(p / 8));
}

// ── The nearest place ────────────────────────────────────────────────────────

TEST(PhGeometryNear, IsTheOneThatTryingAllOfThemFinds) {
  const auto ball =
      fromMesh(*PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 24, 16), true);
  const PhGeometryNear near(ball);
  for (int i = 0; i < 200; ++i) {
    const auto at = [&](uint64_t seed) {
      return float(PhNoise::smooth(i * 1.7, 0.3, 0.9, 0.0, seed)) * 2.0f;
    };
    const PhVector3f place(at(1), at(2), at(3));
    const auto found = near.nearest(place);
    ASSERT_TRUE(found);
    EXPECT_LE(found->distance, std::abs(place.length() - 0.5f) + 0.01f);
    PhVector3f of(0, 0, 0);
    float sum = 0.0f;
    for (size_t k = 0; k < 3; ++k) {
      of += ball->positions()[found->points[k]] * found->shares[k];
      sum += found->shares[k];
    }
    EXPECT_NEAR(sum, 1.0f, 1e-5f);
    EXPECT_LT((of - found->at).length(), 1e-5f);
  }
  EXPECT_FALSE(near.nearest({5, 0, 0}, 1.0f));
  EXPECT_TRUE(near.nearest({5, 0, 0}, 5.0f));
  // Points alone, and a line.
  auto points = std::make_shared<PhGeometry>();
  points->setPositions({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}});
  EXPECT_EQ(PhGeometryNear(points).nearest({1.2f, 3, 0})->points[0], 1u);
  EXPECT_NEAR(PhGeometryNear(line({0, 0, 0}, {2, 0, 0}, 2))
                  .nearest({1.2f, 3, 0})
                  ->at.x(),
              1.2f, 1e-5f);
  EXPECT_FALSE(PhGeometryNear(std::make_shared<PhGeometry>()).nearest({}));
}

TEST(PhGeometryRebuild, ValuesComeFromTheNearestPlace) {
  auto two = std::make_shared<PhGeometry>();
  two->setPositions({{-1, 0, 0}, {1, 0, 0}});
  two->setColumn(Part::Points, "heat", std::vector<float>{10, 20});
  two->setColumn(Part::Points, "which", std::vector<std::string>{"l", "r"});
  const auto sheet = grid(2, 1, 8, 1);
  std::vector<std::string> missing;
  const auto made = Rebuild::copyValues(sheet, two, {}, &missing);
  EXPECT_TRUE(missing.empty());
  const auto *heat = made->find<float>(Part::Points, "heat");
  const auto *which = made->find<std::string>(Part::Points, "which");
  ASSERT_TRUE(heat && which);
  for (size_t p = 0; p < sheet->pointCount(); ++p)
    if (const float x = sheet->positions()[p].x(); x != 0.0f) {
      EXPECT_EQ((*heat)[p], x < 0 ? 10.0f : 20.0f);
      EXPECT_EQ((*which)[p], x < 0 ? "l" : "r");
    }
  // Further away it keeps what it has.
  const auto close = Rebuild::copyValues(
      made, transform(two, PhMatrix4f::Identity()),
      {.names = {"heat", "none"}, .part = Part::Faces, .within = 0.3f},
      &missing);
  EXPECT_EQ(missing, std::vector<std::string>{"none"});
  const auto *some = close->find<float>(Part::Faces, "heat");
  ASSERT_TRUE(some);
  EXPECT_EQ((*some)[0], 10.0f);
  EXPECT_EQ((*some)[3], 0.0f);
  // Onto the other one.
  const auto ball =
      fromMesh(*PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 48, 32), true);
  const auto onto =
      Rebuild::copyValues(box(2.0f), ball, {.names = {"position"}});
  for (const PhVector3f &at : onto->positions())
    EXPECT_NEAR(at.length(), 0.5f, 0.01f);
}

// ── By way of a mesh ─────────────────────────────────────────────────────────

TEST(PhGeometryRebuild, ValuesAreThereAfterABevel) {
  auto from =
      std::make_shared<PhGeometry>(*numbered(box(), Part::Faces, "which"));
  std::vector<float> heights;
  for (const PhVector3f &at : from->positions())
    heights.push_back(at.y());
  from->setColumn(Part::Points, "height", heights);
  const auto made = Rebuild::throughMesh(
      from, [](const Rebuild::Mesh &mesh, std::span<const float> much) {
        EXPECT_TRUE(much.empty());
        return PhMeshRebuild::bevel(mesh, {.width = 0.1f});
      });
  EXPECT_EQ(made->faceCount(), 6u + 12u + 8u);
  EXPECT_LT(volumeOf(made), 1.0);
  const auto *which = made->find<int32_t>(Part::Faces, "which");
  const auto *height = made->find<float>(Part::Points, "height");
  ASSERT_TRUE(which && height);
  EXPECT_EQ(std::set<int32_t>(which->begin(), which->end()).size(), 6u);
  for (size_t p = 0; p < height->size(); ++p)
    EXPECT_NEAR((*height)[p], made->positions()[p].y(), 1e-4f);
}

TEST(PhGeometryRebuild, ThePiecesAreTheWhole) {
  const auto from = box();
  Rebuild::Break how{
      .cells = {.seeds = PhMeshRebuild::scatter(toMesh(from), 12, 3)},
      .slot = 2};
  Rebuild::Broken broken;
  const auto made = Rebuild::fracture(from, how, &broken);
  EXPECT_GE(broken.pieces, 12);
  EXPECT_EQ(broken.left, 0);
  EXPECT_NEAR(volumeOf(made), 1.0, 1e-3);
  const auto *piece = made->find<int32_t>(Part::Faces, "piece");
  const auto *inside = made->find<int32_t>(Part::Faces, "inside");
  const auto *slots = made->find<int32_t>(Part::Faces, "material");
  ASSERT_TRUE(piece && inside && slots);
  EXPECT_EQ(std::set<int32_t>(piece->begin(), piece->end()).size(),
            size_t(broken.pieces));
  const auto areas = facingOf(*made).areas;
  double outside = 0.0;
  for (size_t f = 0; f < areas.size(); ++f) {
    EXPECT_EQ((*slots)[f], (*inside)[f] ? 2 : 0);
    outside += (*inside)[f] ? 0.0f : areas[f];
  }
  EXPECT_NEAR(outside, 6.0, 1e-3);
  // Apart they are as large, and further out.
  how.apart = 1.0f;
  const auto apart = Rebuild::fracture(from, how);
  EXPECT_NEAR(volumeOf(apart), 1.0, 1e-3);
  EXPECT_GT(boundsOf(apart).max.x(), 0.7f);
}

TEST(PhGeometryRebuild, WhatIsCutIsClosed) {
  int left = -1;
  const auto half =
      Rebuild::cut(numbered(box(), Part::Faces, "which"),
                   {.way = {0, 2, 0}, .to = 0.25f, .slot = 1}, &left);
  EXPECT_EQ(left, 0);
  EXPECT_NEAR(volumeOf(half), 0.25, 1e-5);
  const auto *inside = half->find<int32_t>(Part::Faces, "inside");
  ASSERT_TRUE(inside);
  EXPECT_EQ(std::ranges::count(*inside, 1), 1);
  EXPECT_TRUE(half->find<int32_t>(Part::Faces, "which"));
  EXPECT_TRUE(Rebuild::cut(box(), {.from = 1.0f, .to = 1.0f})->isEmpty());
  // Through a mirror, the half there is becomes a whole.
  const auto whole = Rebuild::mirror(half, 1, -0.25f, false, false);
  EXPECT_NEAR(volumeOf(whole), 0.5, 1e-5);
  EXPECT_NEAR(volumeOf(Rebuild::mirror(box(), 0, 0.25f, true, true)), 1.5,
              1e-5);
}

// ── Pictures ─────────────────────────────────────────────────────────────────

TEST(PhGeometryRebuild, APictureLiesOnIt) {
  const auto onBox =
      Rebuild::layOut(box(), Rebuild::Layout::Box, 1, true, {2, 1});
  const auto *uvs = onBox->find<PhVector2f>(Part::Corners, "uv");
  ASSERT_TRUE(uvs);
  float most = 0.0f;
  for (const PhVector2f &uv : *uvs)
    most = std::max(most, uv.x());
  EXPECT_NEAR(most, 2.0f, 1e-5f);
  // As its mesh's has it, but for how the corners are shared.
  const auto tube =
      fromMesh(*PhPrimitiveMesh3d::makeCylinderGeometry(0.5f, 1.0f, 32), true);
  const auto rolled =
      Rebuild::layOut(tube, Rebuild::Layout::Cylinder, 1, true, {1, 1});
  const auto *round = rolled->find<PhVector2f>(Part::Corners, "uv");
  ASSERT_TRUE(round);
  for (size_t face = 0; face < rolled->faceCount(); ++face)
    if (rolled->cornersOf(face).size() == 4) {
      float low = 9.0f, high = -9.0f;
      for (uint32_t c = rolled->starts()[face]; c < rolled->starts()[face + 1];
           ++c) {
        low = std::min(low, (*round)[c].x());
        high = std::max(high, (*round)[c].x());
      }
      EXPECT_NEAR(high - low, 1.0f / 32.0f, 1e-4f) << "no seam within one";
    }
}

TEST(PhGeometryRebuild, TakesApartWhatItIsOf) {
  const Geometry small = box(1.0f), large = box(2.0f);
  const Geometry both = merge(std::array<Geometry, 2>{small, large});
  // Without a value, by what hangs together.
  auto parts = Rebuild::split(both, "piece");
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_NEAR(volumeOf(parts[0]), 1.0, 1e-5);
  EXPECT_NEAR(volumeOf(parts[1]), 8.0, 1e-4);

  // By a value, in its order.
  auto made = std::make_shared<PhGeometry>(*small);
  std::vector<int32_t> kinds;
  for (size_t f = 0; f < made->faceCount(); ++f)
    kinds.push_back(f < 2 ? 7 : -3);
  ASSERT_TRUE(made->setColumn(Part::Faces, "kind", kinds));
  parts = Rebuild::split(made, "kind");
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_EQ(parts[0]->faceCount(), 4u);
  EXPECT_EQ(parts[1]->faceCount(), 2u);
  EXPECT_TRUE(merge(parts)->column(Part::Corners, "uv"));

  const auto faces = Rebuild::each(small, Part::Faces);
  ASSERT_EQ(faces.size(), 6u);
  for (const Geometry &face : faces) {
    EXPECT_EQ(face->pointCount(), 4u);
    EXPECT_NEAR(areaOf(face), 1.0, 1e-5);
  }
  const auto points = Rebuild::each(small, Part::Points);
  ASSERT_EQ(points.size(), 8u);
  EXPECT_EQ(points[3]->positions()[0], small->positions()[3]);
}

TEST(PhGeometryRebuild, SticksToASurface) {
  const auto ball =
      fromMesh(*PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 64, 32), true);
  const Geometry sheet = transform(grid(1.0f, 1.0f, 8, 8), [] {
    Eigen::Matrix4f up = Eigen::Matrix4f::Identity();
    up(1, 3) = 3.0f;
    return PhMatrix4f(up);
  }());
  const Geometry on =
      Rebuild::stick(sheet, ball, {.above = 0.5f, .turn = true});
  const auto *normals = on->find<PhVector3f>(Part::Points, "normal");
  ASSERT_TRUE(normals);
  for (size_t p = 0; p < on->pointCount(); ++p) {
    const PhVector3f &at = on->positions()[p];
    EXPECT_NEAR(at.norm(), 1.5f, 0.02f);
    EXPECT_GT((*normals)[p].dot(PhVector3f(at / at.norm())), 0.99f);
  }
  // Too far away to.
  EXPECT_TRUE(Rebuild::stick(sheet, ball, {.within = 0.5f})
                  ->isSameAs(*moved(sheet, {sheet->positions().begin(),
                                            sheet->positions().end()})));

  const Geometry far = Rebuild::measure(sheet, ball, "far", 2.1f);
  const auto *distances = far->find<float>(Part::Points, "far");
  ASSERT_TRUE(distances);
  for (size_t p = 0; p < far->pointCount(); ++p)
    EXPECT_NEAR((*distances)[p],
                std::min(far->positions()[p].norm() - 1.0f, 2.1f), 0.01f);
}

TEST(PhGeometryRebuild, ScattersWithRoomBetween) {
  const Geometry sheet = grid(4.0f, 4.0f, 1, 1);
  const Geometry points = scatter(sheet, {.count = 5000.0f, .spacing = 0.25f});
  // As close as it can be there would be about 295, and at random some 180.
  EXPECT_GT(points->pointCount(), 150u);
  EXPECT_LT(points->pointCount(), 296u);
  const auto at = points->positions();
  for (size_t a = 0; a < at.size(); ++a)
    for (size_t b = a + 1; b < at.size(); ++b)
      ASSERT_GE((at[a] - at[b]).norm(), 0.25f);
}
