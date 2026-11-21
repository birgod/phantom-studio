#include <cv/PhRoomPlanes.hpp>

#include <cmath>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A 4 m by 3 m room, 2.5 m high, and a table 0.7 m high: one point every
// 5 cm of every face, as a map holds them.
PhPointCloud roomWithATable() {
  std::vector<PhPointCloud::Point> points;
  const auto face = [&](auto at, float w, float h, const PhColor &color) {
    for (float a = 0.0f; a <= w; a += 0.05f)
      for (float b = 0.0f; b <= h; b += 0.05f)
        points.push_back({at(a, b), color, 0.0f});
  };
  const PhColor floorColor(0.5f, 0.4f, 0.3f), wallColor(0.9f, 0.9f, 0.85f);
  face([](float a, float b) { return PhVector3f(-2 + a, 0, -1.5f + b); }, 4, 3,
       floorColor);
  face([](float a, float b) { return PhVector3f(-2 + a, 2.5f, -1.5f + b); }, 4,
       3, PhColor::White);
  face([](float a, float b) { return PhVector3f(-2, a, -1.5f + b); }, 2.5f, 3,
       wallColor);
  face([](float a, float b) { return PhVector3f(2, a, -1.5f + b); }, 2.5f, 3,
       wallColor);
  face([](float a, float b) { return PhVector3f(-2 + a, b, -1.5f); }, 4, 2.5f,
       wallColor);
  face([](float a, float b) { return PhVector3f(-2 + a, b, 1.5f); }, 4, 2.5f,
       wallColor);
  face([](float a, float b) { return PhVector3f(0.5f + a, 0.7f, -0.5f + b); },
       1.0f, 0.6f, PhColor(0.2f, 0.1f, 0.05f));
  PhPointCloud cloud;
  cloud.setPoints(points);
  return cloud;
}

} // namespace

TEST(PhRoomPlanes, FindsTheFloorTheCeilingTheWallsAndATable) {
  const PhVector3f inside(0.0f, 1.2f, 0.0f);
  const auto planes = phFindRoomPlanes(roomWithATable(), inside);
  int floors = 0, ceilings = 0, walls = 0, others = 0;
  for (const PhRoomPlane &plane : planes) {
    const Eigen::Vector3f n = plane.plane.normal.toEigen();
    // Facing in.
    EXPECT_GT(n.dot(inside.toEigen()) - plane.plane.distance, 0.0f);
    // The outline lies on the plane and is wound along its normal.
    ASSERT_GE(plane.outline.size(), 3u);
    for (const PhVector3f &corner : plane.outline)
      EXPECT_NEAR(n.dot(corner.toEigen()), plane.plane.distance, 0.01f);
    const Eigen::Vector3f a = plane.outline[0].toEigen();
    const Eigen::Vector3f b = plane.outline[1].toEigen();
    const Eigen::Vector3f c = plane.outline[2].toEigen();
    EXPECT_GT((b - a).cross(c - a).dot(n), 0.0f);
    switch (plane.kind) {
    case PhRoomPlane::Kind::Floor:
      ++floors;
      EXPECT_NEAR(plane.plane.distance, 0.0f, 0.01f);
      EXPECT_NEAR(plane.color.r, 0.5f, 0.05f);
      break;
    case PhRoomPlane::Kind::Ceiling:
      ++ceilings;
      EXPECT_NEAR(-plane.plane.distance, 2.5f, 0.01f);
      break;
    case PhRoomPlane::Kind::Wall:
      ++walls;
      EXPECT_NEAR(std::abs(n.y()), 0.0f, 0.01f);
      break;
    case PhRoomPlane::Kind::Other:
      ++others;
      // The table: level, 0.7 m up, facing up.
      EXPECT_NEAR(plane.plane.distance, 0.7f, 0.01f);
      break;
    }
  }
  EXPECT_EQ(floors, 1);
  EXPECT_EQ(ceilings, 1);
  EXPECT_EQ(walls, 4);
  EXPECT_EQ(others, 1);

  // As a mesh: a fan per plane, every triangle facing in.
  const PhMesh3d mesh = phRoomPlanesMesh(planes);
  ASSERT_TRUE(mesh.isValid());
  std::vector<PhMesh3d::Vertex> vertices(mesh.getVertexCount());
  std::memcpy(vertices.data(), mesh.getVertexData().data(),
              vertices.size() * sizeof(PhMesh3d::Vertex));
  std::vector<uint32_t> indices(mesh.getIndexCount());
  std::memcpy(indices.data(), mesh.getIndexData().data(),
              indices.size() * sizeof(uint32_t));
  for (size_t t = 0; t < indices.size(); t += 3) {
    const PhMesh3d::Vertex &a = vertices[indices[t]];
    const Eigen::Vector3f n =
        (vertices[indices[t + 1]].position.toEigen() - a.position.toEigen())
            .cross(vertices[indices[t + 2]].position.toEigen() -
                   a.position.toEigen());
    EXPECT_GT(n.dot(a.normal.toEigen()), 0.0f);
  }
}

// The same wall line in two rooms with a gap between is two walls, not one
// stretched across the gap.
TEST(PhRoomPlanes, ApartIsTwoPlanes) {
  std::vector<PhPointCloud::Point> points;
  for (float x : {-3.0f, 1.0f})
    for (float a = 0.0f; a <= 2.0f; a += 0.05f)
      for (float y = 0.0f; y <= 2.0f; y += 0.05f)
        points.push_back({PhVector3f(x + a, y, 2.0f), PhColor::White, 0.0f});
  PhPointCloud cloud;
  cloud.setPoints(points);
  const auto planes = phFindRoomPlanes(cloud, PhVector3f(0.0f, 1.0f, 0.0f));
  ASSERT_EQ(planes.size(), 2u);
  for (const PhRoomPlane &plane : planes) {
    float lo = 1e9f, hi = -1e9f;
    for (const PhVector3f &corner : plane.outline) {
      lo = std::min(lo, corner.x());
      hi = std::max(hi, corner.x());
    }
    EXPECT_NEAR(hi - lo, 2.0f, 0.06f);
  }
}

// A floor seen in two rooms is two pieces, both the floor; a table is not.
TEST(PhRoomPlanes, TheFloorThroughADoorIsStillTheFloor) {
  std::vector<PhPointCloud::Point> points;
  for (float x : {-4.0f, 1.0f})
    for (float a = 0.0f; a <= 3.0f; a += 0.05f)
      for (float z = 0.0f; z <= 3.0f; z += 0.05f)
        points.push_back({PhVector3f(x + a, 0.0f, z), PhColor::White, 0.0f});
  for (float a = 0.0f; a <= 1.0f; a += 0.05f)
    for (float z = 0.0f; z <= 1.0f; z += 0.05f)
      points.push_back({PhVector3f(2.0f + a, 0.7f, z), PhColor::White, 0.0f});
  PhPointCloud cloud;
  cloud.setPoints(points);
  const auto planes = phFindRoomPlanes(cloud, PhVector3f(0.0f, 1.2f, 1.0f));
  int floors = 0, others = 0;
  for (const PhRoomPlane &plane : planes) {
    floors += plane.kind == PhRoomPlane::Kind::Floor;
    others += plane.kind == PhRoomPlane::Kind::Other;
  }
  EXPECT_EQ(floors, 2);
  EXPECT_EQ(others, 1);
}
