#include <core/PhMeshRows.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>

#include <gtest/gtest.h>

// Rows of numbers joined into a mesh, and a mesh taken apart into rows.
namespace {

using PhMeshRows::Face;
using PhMeshRows::Points;

// 1 where the corners of every triangle go round facing its normals, as those
// of a box do, -1 where all go the other way.
float windingOf(const PhMesh3d &mesh) {
  const auto vertices = mesh.vertices();
  const auto *index =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  float least = 1.0f, most = -1.0f;
  for (uint32_t i = 0; i + 2 < mesh.indexCount(); i += 3) {
    const auto at = [&](uint32_t k) {
      return vertices[index[i + k]].position.toEigen();
    };
    const Eigen::Vector3f across =
        Eigen::Vector3f(at(1) - at(0)).cross(Eigen::Vector3f(at(2) - at(0)));
    if (across.norm() < 1e-9f)
      continue;
    const float with =
        across.normalized().dot(vertices[index[i]].normal.toEigen());
    least = std::min(least, with);
    most = std::max(most, with);
  }
  return least > 0.0f ? 1.0f : most < 0.0f ? -1.0f : 0.0f;
}

Points sheet(int across, int down) {
  Points points;
  for (int j = 0; j < down; ++j)
    for (int i = 0; i < across; ++i)
      points.at.push_back({float(i), 0.0f, float(j)});
  return points;
}

} // namespace

TEST(PhMeshRows, AGridIsASheetThatFacesUp) {
  Points points = sheet(4, 3);
  points.at.push_back({9.0f, 9.0f, 9.0f}); // fills no row
  const auto mesh = PhMeshRows::grid(points, 4, false, false, {});
  ASSERT_TRUE(mesh->isValid());
  EXPECT_EQ(mesh->indexCount(), 3u * 2 * 6);
  EXPECT_EQ(mesh->vertices().size(), 12u);
  EXPECT_FLOAT_EQ(mesh->localBounds().max.x(), 3.0f);
  EXPECT_EQ(windingOf(*PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1)), 1.0f);
  EXPECT_EQ(windingOf(*mesh), 1.0f);
  for (const auto &vertex : mesh->vertices())
    EXPECT_NEAR(vertex.normal.y(), 1.0f, 1e-6f);
  EXPECT_FLOAT_EQ(mesh->vertices()[11].texCoord.x(), 1.0f);
  EXPECT_FLOAT_EQ(mesh->vertices()[11].texCoord.y(), 1.0f);

  const auto flipped =
      PhMeshRows::grid(points, 4, false, false, {.flip = true});
  EXPECT_NEAR(flipped->vertices()[0].normal.y(), -1.0f, 1e-6f);
  EXPECT_EQ(windingOf(*flipped), 1.0f);

  EXPECT_FALSE(PhMeshRows::grid(sheet(4, 1), 4, false, false, {})->isValid());
  EXPECT_FALSE(PhMeshRows::grid({}, 4, true, true, {})->isValid());
}

TEST(PhMeshRows, AClosedGridIsATubeWithoutASeam) {
  Points points;
  const int across = 12;
  for (int j = 0; j < 3; ++j)
    for (int i = 0; i < across; ++i) {
      const float turn = 2.0f * std::numbers::pi_v<float> * i / across;
      points.at.push_back({std::cos(turn), float(j), std::sin(turn)});
    }
  const auto mesh =
      PhMeshRows::grid(points, across, true, false, {.creaseDegrees = 60.0f});
  EXPECT_EQ(mesh->indexCount(), uint32_t(across) * 2 * 6);
  EXPECT_NE(windingOf(*mesh), 0.0f);
  float most = 0.0f;
  for (const auto &vertex : mesh->vertices()) {
    // Straight out or straight in, where it closes as everywhere.
    EXPECT_NEAR(std::abs(vertex.normal.x() * vertex.position.x() +
                         vertex.normal.z() * vertex.position.z()),
                1.0f, 1e-3f);
    most = std::max(most, vertex.texCoord.x());
  }
  EXPECT_FLOAT_EQ(most, 1.0f);
  // Closed both ways every edge has a face on either side.
  const auto ring = PhMeshRows::grid(points, across, true, true, {});
  EXPECT_EQ(ring->indexCount(), uint32_t(across) * 3 * 6);
}

TEST(PhMeshRows, FacesAreSharpWhereTheyBendMore) {
  // Two squares at a right angle that share two points.
  Points points;
  points.at = {{0, 0, 0}, {0, 0, 1}, {1, 0, 1},
               {1, 0, 0}, {0, 1, 0}, {0, 1, 1}};
  const std::vector<Face> faces = {
      {0, 1, 2}, {0, 2, 3}, {0, 4, 5}, {0, 5, 1}, {0, 1, 77}};
  size_t lost = 0;
  const auto sharp =
      PhMeshRows::faces(points, faces, {.creaseDegrees = 60.0f}, &lost);
  EXPECT_EQ(lost, 1u);
  EXPECT_EQ(sharp->indexCount(), 12u);
  EXPECT_EQ(sharp->vertices().size(), 8u);
  for (const auto &vertex : sharp->vertices())
    EXPECT_NEAR(
        std::max({std::abs(vertex.normal.x()), std::abs(vertex.normal.y()),
                  std::abs(vertex.normal.z())}),
        1.0f, 1e-5f);
  EXPECT_EQ(windingOf(*sharp), 1.0f);
  const auto smooth = PhMeshRows::faces(points, faces, {});
  EXPECT_EQ(smooth->vertices().size(), 6u);
  EXPECT_NEAR(smooth->vertices()[0].normal.x(), std::sqrt(0.5f), 1e-5f);

  // Its own normals and colours are taken as they are.
  points.normals.assign(6, {0, 0, 1});
  points.colors.assign(6, PhColor(0.25f, 0.5f, 0.75f, 1.0f));
  const auto given = PhMeshRows::faces(points, faces, {.creaseDegrees = 1.0f});
  EXPECT_EQ(given->vertices().size(), 6u);
  EXPECT_FLOAT_EQ(given->vertices()[3].normal.z(), 1.0f);
  EXPECT_FLOAT_EQ(given->vertices()[3].color.g, 0.5f);
}

TEST(PhMeshRows, ALineGoesFromPointToPoint) {
  Points points;
  points.at = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}};
  const auto open = PhMeshRows::line(points, false);
  EXPECT_EQ(open->topology(), PhMesh3d::Topology::Lines);
  EXPECT_EQ(open->indexCount(), 4u);
  EXPECT_EQ(PhMeshRows::line(points, true)->indexCount(), 6u);
  points.at.resize(1);
  EXPECT_FALSE(PhMeshRows::line(points, true)->isValid());
}

TEST(PhMeshRows, AMeshComesBackFromItsRows) {
  const auto box = PhPrimitiveMesh3d::makeBoxGeometry(1, 2, 3);
  std::vector<Face> faces;
  const Points places = PhMeshRows::pointsOf(*box, true, &faces);
  EXPECT_EQ(places.at.size(), 8u);
  EXPECT_EQ(faces.size(), 12u);
  Points only;
  only.at = places.at;
  const auto back = PhMeshRows::faces(only, faces, {.creaseDegrees = 30.0f});
  EXPECT_EQ(back->vertices().size(), 24u) << "sharp edges again";
  EXPECT_EQ(windingOf(*back), 1.0f);

  const Points all = PhMeshRows::pointsOf(*box, false, &faces);
  EXPECT_EQ(all.at.size(), box->vertices().size());
  const auto same = PhMeshRows::faces(all, faces, {});
  EXPECT_EQ(same->indexCount(), box->indexCount());
  for (size_t i = 0; i < all.at.size(); ++i) {
    EXPECT_EQ(same->vertices()[i].normal, box->vertices()[i].normal);
    EXPECT_EQ(same->vertices()[i].texCoord, box->vertices()[i].texCoord);
  }
}

TEST(PhMeshRows, AHundredThousandPointsTakeNoTimeToSpeakOf) {
  const Points points = sheet(400, 250);
  const auto begin = std::chrono::steady_clock::now();
  const auto mesh =
      PhMeshRows::grid(points, 400, false, false, {.creaseDegrees = 60.0f});
  const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - begin)
                        .count();
  RecordProperty("ms", std::to_string(ms));
  std::printf("100,000 points: %.1f ms\n", ms);
  EXPECT_EQ(mesh->vertices().size(), points.at.size());
  EXPECT_LT(ms, 5000.0);
}
