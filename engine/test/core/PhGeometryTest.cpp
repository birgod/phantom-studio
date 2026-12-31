#include <core/PhGeometry.hpp>
#include <core/PhGeometryFormula.hpp>
#include <core/PhGeometryModify.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using namespace PhGeometryModify;
using Part = PhGeometryPart;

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

std::vector<float> formula(const Geometry &geometry, Part part,
                           const std::string &text,
                           const PhGeometryFormula::Given &given = {}) {
  std::string error;
  auto numbers =
      PhGeometryFormula(text).numbers(*geometry, part, given, &error);
  EXPECT_TRUE(numbers) << error;
  return numbers.value_or(std::vector<float>{});
}

} // namespace

TEST(PhGeometry, ABoxHasSixFacesAndEightPoints) {
  const Geometry made = box();
  EXPECT_EQ(made->pointCount(), 8u);
  EXPECT_EQ(made->faceCount(), 6u);
  EXPECT_EQ(made->cornerCount(), 24u);
  EXPECT_NEAR(volumeOf(made), 1.0, 1e-5);
  EXPECT_GT(worstNormal(made), 0.999f);
  const Geometry triangles =
      fromMesh(*PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f));
  EXPECT_EQ(triangles->pointCount(), 8u);
  EXPECT_EQ(triangles->faceCount(), 12u);
}

TEST(PhGeometry, WhatIsRoundKeepsItsShapeAndItsNormals) {
  const auto cylinder = PhPrimitiveMesh3d::makeCylinderGeometry(0.5f, 1.0f, 16);
  const Geometry made = fromMesh(*cylinder, true);
  EXPECT_EQ(made->faceCount(), 18u) << "sixteen sides and two ends";
  EXPECT_EQ(made->pointCount(), 32u);
  EXPECT_NEAR(volumeOf(made),
              8.0 * 0.25 * std::sin(2.0 * std::numbers::pi / 16.0), 1e-4);
  const auto back = toMesh(made);
  EXPECT_EQ(back->vertexCount(), 66u + 0u) << "a seam in the picture";
  const Geometry ball =
      fromMesh(*PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 24, 12), true);
  EXPECT_EQ(ball->faceCount(), 24u * 12u);
  EXPECT_GT(volumeOf(ball), 0.48);
  EXPECT_GT(worstNormal(ball), 0.9f);
}

// A dent in it, which a fan of triangles would cover.
TEST(PhGeometry, AHollowFaceStaysWithinItself) {
  auto made = std::make_shared<PhGeometry>();
  made->setPositions(
      {{0, 0, 0}, {0, 0, 2}, {2, 0, 2}, {2, 0, 0}, {1, 0, 1.5f}});
  made->setFaces({0, 1, 2, 3, 4}, {0, 5});
  const auto mesh = toMesh(made);
  EXPECT_EQ(mesh->indexCount(), 9u);
  double area = 0.0;
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh->indexData().data());
  for (int i = 0; i < 9; i += 3) {
    const auto at = [&](int k) {
      return mesh->vertices()[indices[i + k]].position.toEigen();
    };
    const Eigen::Vector3f cross = (at(1) - at(0)).cross(at(2) - at(0));
    EXPECT_GE(cross.y(), 0.0f);
    area += 0.5 * cross.norm();
  }
  EXPECT_NEAR(area, areaOf(made), 1e-5);
  EXPECT_NEAR(area, 2.5, 1e-5);
}

TEST(PhGeometry, WhatItStartsFromFacesUp) {
  for (const Geometry &made :
       {grid(2.0f, 1.0f, 4, 3), circle(1.0f, 32, false)}) {
    for (const PhVector3f &normal : facingOf(*made).normals)
      EXPECT_NEAR(normal.y(), 1.0f, 1e-5f);
    EXPECT_GT(worstNormal(made), 0.999f);
  }
  EXPECT_NEAR(areaOf(grid(2.0f, 1.0f, 4, 3)), 2.0, 1e-5);
  EXPECT_EQ(grid(2.0f, 1.0f, 4, 3)->pointCount(), 20u);
  const Geometry way = line({0, 0, 0}, {0, 1, 0}, 5);
  EXPECT_EQ(way->pointCount(), 5u);
  const auto drawn = toMesh(way);
  EXPECT_EQ(drawn->topology(), PhMesh3d::Topology::Lines);
  EXPECT_EQ(drawn->indexCount(), 8u);
  EXPECT_EQ(toMesh(circle(1.0f, 6, true))->indexCount(), 12u);
  EXPECT_EQ(fromMesh(*drawn)->faceCount(), 1u) << "one line again";
}

TEST(PhGeometry, AMirrorImageStillFacesOut) {
  Eigen::Matrix4f by = Eigen::Matrix4f::Identity();
  by(0, 0) = -2.0f;
  by(1, 3) = 3.0f;
  const Geometry made = transform(box(), PhMatrix4f(by));
  EXPECT_NEAR(volumeOf(made), 2.0, 1e-4);
  EXPECT_GT(worstNormal(made), 0.999f);
}

TEST(PhGeometry, OfSeveralEachHasWhatTheOthersHave) {
  auto red = std::make_shared<PhGeometry>(*box());
  ASSERT_TRUE(red->setColumn(Part::Points, "color",
                             std::vector<PhVector4f>(8, {1, 0, 0, 1})));
  ASSERT_TRUE(
      red->setColumn(Part::Faces, "speed", std::vector<float>(6, 2.0f)));
  EXPECT_FALSE(red->setColumn(Part::Faces, "speed", std::vector<float>(5)));
  auto bare = std::make_shared<PhGeometry>(*box());
  bare->removeColumn(Part::Corners, "normal");
  const Geometry both = merge(std::vector<Geometry>{red, bare});
  EXPECT_EQ(both->pointCount(), 16u);
  EXPECT_EQ(both->faceCount(), 12u);
  const auto *colors = both->find<PhVector4f>(Part::Points, "color");
  ASSERT_NE(colors, nullptr);
  EXPECT_EQ((*colors)[0].y(), 0.0f);
  EXPECT_EQ((*colors)[12].y(), 1.0f) << "white where there was none";
  EXPECT_EQ((*both->find<float>(Part::Faces, "speed"))[5], 2.0f);
  EXPECT_EQ((*both->find<float>(Part::Faces, "speed"))[6], 0.0f);
  EXPECT_GT(worstNormal(both), 0.999f);
}

TEST(PhGeometry, WhatIsTakenAwayTakesItsFacesAndPoints) {
  const Geometry sheet = grid(1.0f, 1.0f, 2, 1);
  const Geometry half = keep(sheet, Part::Faces, std::vector<char>{1, 0});
  EXPECT_EQ(half->faceCount(), 1u);
  EXPECT_EQ(half->pointCount(), 4u);
  EXPECT_EQ(half->columns(Part::Corners).size(), 2u);
  std::vector<char> stays(6, 1);
  stays[0] = 0;
  const Geometry cut = keep(sheet, Part::Points, stays);
  EXPECT_EQ(cut->pointCount(), 5u);
  EXPECT_EQ(cut->faceCount(), 1u);
  EXPECT_EQ(keep(sheet, Part::Faces, std::vector<char>{1, 1}), sheet);
}

TEST(PhGeometry, PointsAreSpreadByTheAreaAndTheSameEachTime) {
  const Geometry made = box(2.0f);
  const Geometry points = scatter(made, {.count = 600.0f, .seed = 7});
  EXPECT_EQ(points->pointCount(), 600u);
  EXPECT_TRUE(points->isSameAs(*scatter(made, {.count = 600.0f, .seed = 7})));
  EXPECT_FALSE(points->isSameAs(*scatter(made, {.count = 600.0f, .seed = 8})));
  const auto *normals = points->find<PhVector3f>(Part::Points, "normal");
  ASSERT_NE(normals, nullptr);
  int up = 0;
  for (size_t i = 0; i < 600; ++i) {
    const PhVector3f &at = points->positions()[i];
    EXPECT_NEAR(
        std::max({std::abs(at.x()), std::abs(at.y()), std::abs(at.z())}), 1.0f,
        1e-4f);
    EXPECT_NEAR(at.toEigen().dot((*normals)[i].toEigen()), 1.0f, 1e-4f);
    up += (*normals)[i].y() > 0.5f;
  }
  EXPECT_NEAR(up, 100, 2);
  EXPECT_EQ(
      scatter(made, {.count = 10.0f, .perSquareMetre = true})->pointCount(),
      240u);
  // Only where it is asked for.
  const std::vector<float> much = formula(made, Part::Faces, "normal.y > 0.5");
  const Geometry above = scatter(made, {.count = 50.0f, .much = much});
  for (const PhVector3f &at : above->positions())
    EXPECT_NEAR(at.y(), 1.0f, 1e-4f);
}

TEST(PhGeometry, CopiesStandOnThePointsAndAreWrittenOutToBeDrawn) {
  const Geometry ground = grid(10.0f, 10.0f, 2, 2);
  auto points = std::make_shared<PhGeometry>(
      *scatter(ground, {.count = 20.0f, .seed = 1}));
  points->setColumn(Part::Points, "size", std::vector<float>(20, 0.5f));
  points->setColumn(Part::Points, "color",
                    std::vector<PhVector3f>(20, {0.0f, 1.0f, 0.0f}));
  const Geometry copies = copyTo(points, box(), {});
  EXPECT_EQ(copies->copyCount(), 20u);
  EXPECT_EQ(copies->pointCount(), 0u);
  EXPECT_NE(copies->column(Part::Copies, "color"), nullptr);
  const Geometry whole = written(copies);
  EXPECT_EQ(whole->pointCount(), 160u);
  EXPECT_NEAR(volumeOf(copies), 20.0 * 0.125, 1e-3);
  EXPECT_GT(worstNormal(copies), 0.999f);
  const auto mesh = toMesh(copies);
  for (const auto &vertex : mesh->vertices())
    EXPECT_EQ(vertex.color, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  // Out of the side of something it stands out of that.
  const Geometry side = copyTo(scatter(box(), {.count = 60.0f}), box(0.1f), {});
  for (size_t i = 0; i < 60; ++i) {
    const auto &place = side->copies()[i].place;
    const Eigen::Vector3f up = place.toEigen().block<3, 1>(0, 1);
    const Eigen::Vector3f at = place.toEigen().block<3, 1>(0, 3);
    EXPECT_NEAR(up.dot(at), 0.5f, 1e-4f);
  }
}

TEST(PhGeometry, FacesArePushedOutOnSidesOfTheirOwn) {
  const Geometry made = box();
  const std::vector<float> up = formula(made, Part::Faces, "normal.y > 0.5");
  const Geometry tower = extrude(made, {.distance = 1.0f, .much = up});
  EXPECT_NEAR(volumeOf(tower), 2.0, 1e-4);
  EXPECT_GT(worstNormal(tower), 0.999f);
  EXPECT_EQ(tower->faceCount(), 10u);
  EXPECT_EQ(tower->pointCount(), 12u);
  // In rather than out, and smaller.
  const Geometry dent =
      extrude(made, {.distance = -0.5f, .inset = 0.5f, .much = up});
  // What a frustum of the two squares takes: 0.5 * (1 + 0.5 + 0.25) / 3.
  EXPECT_NEAR(volumeOf(dent), 1.0 - 0.5 * 1.75 / 3.0, 1e-4);
  EXPECT_GT(worstNormal(dent), 0.999f);
  // The new faces are told from the old.
  float tops = 0.0f, sides = 0.0f;
  for (const float each : formula(tower, Part::Faces, "top"))
    tops += each;
  for (const float each : formula(tower, Part::Faces, "side"))
    sides += each;
  EXPECT_EQ(tops, 1.0f);
  EXPECT_EQ(sides, 4.0f);
}

TEST(PhGeometry, FacesThatGoTogetherStayOnePiece) {
  const Geometry sheet = grid(2.0f, 2.0f, 4, 4);
  const Geometry slab = extrude(sheet, {.distance = 0.5f, .together = true});
  EXPECT_EQ(slab->faceCount(), 16u + 16u) << "sides only round the outside";
  for (size_t face = 0; face < 16; ++face)
    for (const uint32_t point : slab->cornersOf(face))
      EXPECT_NEAR(slab->positions()[point].y(), 0.5f, 1e-5f);
  // A box all of whose faces go keeps its corners square.
  const Geometry larger = extrude(box(), {.distance = 0.5f, .together = true});
  EXPECT_NEAR(volumeOf(larger), 8.0, 1e-3);
  EXPECT_EQ(larger->pointCount(), 8u);
}

TEST(PhGeometry, NormalsTurnWithWhatIsMovedAndHardEdgesStay) {
  const Geometry ball =
      fromMesh(*PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 24, 12), true);
  std::vector<PhVector3f> flat;
  for (const PhVector3f &at : ball->positions())
    flat.emplace_back(at.x() * 1.5f, at.y() * 0.6f, at.z());
  // As they are worked out for the same done as a whole.
  Eigen::Matrix4f by = Eigen::Matrix4f::Identity();
  by.diagonal() << 1.5f, 0.6f, 1.0f, 1.0f;
  const Geometry squashed = moved(ball, flat);
  const Geometry exact = transform(ball, PhMatrix4f(by));
  const auto &one = *squashed->find<PhVector3f>(Part::Corners, "normal");
  const auto &other = *exact->find<PhVector3f>(Part::Corners, "normal");
  for (size_t c = 0; c < one.size(); ++c)
    EXPECT_GT(one[c].toEigen().dot(other[c].toEigen()), 0.98f);
  std::vector<PhVector3f> leaning;
  const Geometry upright = box();
  for (const PhVector3f &at : upright->positions())
    leaning.emplace_back(at.x() + at.y(), at.y(), at.z());
  const Geometry leans = moved(upright, leaning);
  EXPECT_GT(worstNormal(leans), 0.999f);
  EXPECT_EQ(toMesh(leans)->vertexCount(), 24u);
}

TEST(PhGeometryFormula, ReadsWhatIsThereByName) {
  auto made = std::make_shared<PhGeometry>(*grid(2.0f, 2.0f, 2, 2));
  EXPECT_EQ(formula(made, Part::Points, "position.x")[2], 1.0f);
  EXPECT_EQ(formula(made, Part::Points, "index / (count - 1)")[8], 1.0f);
  EXPECT_NEAR(formula(made, Part::Faces, "area")[0], 1.0f, 1e-5f);
  EXPECT_NEAR(formula(made, Part::Faces, "position.x")[0], -0.5f, 1e-5f);
  EXPECT_EQ(formula(made, Part::Points, "index * much", {{"much", 3.0}})[2],
            6.0f);
  const auto random = formula(made, Part::Points, "random(index)");
  EXPECT_NE(random[0], random[1]);
  EXPECT_TRUE(std::ranges::all_of(
      random, [](float r) { return r >= 0.0f && r <= 1.0f; }));
  // From faces to their points, and back.
  made->setColumn(Part::Faces, "height", std::vector<float>{0, 1, 2, 3});
  EXPECT_NEAR(formula(made, Part::Points, "height")[4], 1.5f, 1e-6f);
  EXPECT_NEAR(formula(made, Part::Corners, "height")[4], 1.0f, 1e-6f);

  std::string error;
  const auto values = PhGeometryFormula("normal * 0.5 + 0.5")
                          .values(*made, Part::Points, {}, &error);
  ASSERT_TRUE(values) << error;
  ASSERT_TRUE(std::holds_alternative<std::vector<PhVector3f>>(*values));
  EXPECT_NEAR(std::get<std::vector<PhVector3f>>(*values)[0].y(), 1.0f, 1e-6f);
  EXPECT_FALSE(
      PhGeometryFormula("speed * 2").values(*made, Part::Points, {}, &error));
  EXPECT_NE(error.find("\"speed\""), std::string::npos) << error;
  EXPECT_FALSE(
      PhGeometryFormula("position").numbers(*made, Part::Points, {}, &error));
  EXPECT_FALSE(PhGeometryFormula("(").error().empty());
}
