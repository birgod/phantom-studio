#include "core/PhTsdfVolume.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::vector<PhMesh3d::Vertex> verticesOf(const PhMesh3d &mesh) {
  std::vector<PhMesh3d::Vertex> out(mesh.getVertexCount());
  std::memcpy(out.data(), mesh.getVertexData().data(),
              out.size() * sizeof(PhMesh3d::Vertex));
  return out;
}

std::vector<uint32_t> indicesOf(const PhMesh3d &mesh) {
  std::vector<uint32_t> out(mesh.getIndexCount());
  std::memcpy(out.data(), mesh.getIndexData().data(),
              out.size() * sizeof(uint32_t));
  return out;
}

// A turn about y (the scene's yaw), and a place.
PhMatrix4f poseAt(float x, float y, float z, float yawDegrees) {
  const float yaw = yawDegrees * std::numbers::pi_v<float> / 180.0f;
  PhMatrix4f pose = PhMatrix4f::Identity();
  pose(0, 0) = std::cos(yaw);
  pose(0, 2) = std::sin(yaw);
  pose(2, 0) = -std::sin(yaw);
  pose(2, 2) = std::cos(yaw);
  pose(0, 3) = x;
  pose(1, 3) = y;
  pose(2, 3) = z;
  return pose;
}

// What a sensor at `pose` sees of the wall z = `wall` (in the volume), as
// points in its own frame: one per ray of a fan, with `noise` metres along the
// ray. 4 cm apart at 2 m: closer than the voxels, as a map's points are (one
// per voxel), or a column of voxels no ray passes is a hole.
PhPointCloud wallSeenFrom(const PhMatrix4f &pose, float wall, float noise,
                          std::mt19937 &random) {
  std::normal_distribution<float> jitter(0.0f, noise);
  const Eigen::Matrix4f m = pose.toEigen();
  const Eigen::Matrix4f back = m.inverse();
  std::vector<PhPointCloud::Point> points;
  for (int i = -30; i <= 30; ++i)
    for (int j = -30; j <= 30; ++j) {
      const Eigen::Vector3f dir =
          m.block<3, 3>(0, 0) * Eigen::Vector3f(i * 0.02f, j * 0.02f, 1.0f);
      const Eigen::Vector3f from = m.block<3, 1>(0, 3);
      if (dir.z() <= 0.0f)
        continue;
      const float t = (wall - from.z()) / dir.z();
      const Eigen::Vector3f hit =
          from + dir * t + dir.normalized() * (noise > 0 ? jitter(random) : 0);
      const Eigen::Vector3f local =
          back.block<3, 3>(0, 0) * hit + back.block<3, 1>(0, 3);
      points.push_back({PhVector3f(local), PhColor(0.8f, 0.2f, 0.1f), 0.0f});
    }
  PhPointCloud cloud;
  cloud.setPoints(points);
  return cloud;
}

} // namespace

// In front of what was seen is positive, behind it negative, and the surface
// lies on the wall, facing where the sensor stood.
TEST(PhTsdfVolume, AWallSeenFromInFrontIsASurfaceFacingTheSensor) {
  PhTsdfVolume volume(0.05f);
  std::mt19937 random(1);
  for (const float x : {-0.2f, 0.0f, 0.2f})
    volume.integrate(
        wallSeenFrom(poseAt(x, 0.0f, 0.0f, x * 20.0f), 2.0f, 0.0f, random),
        poseAt(x, 0.0f, 0.0f, x * 20.0f));

  const auto front = volume.sampleAt(PhVector3f(0.0f, 0.0f, 1.92f));
  const auto behind = volume.sampleAt(PhVector3f(0.0f, 0.0f, 2.08f));
  ASSERT_TRUE(front && behind);
  EXPECT_GT(front->distance, 0.0f);
  EXPECT_LT(behind->distance, 0.0f);
  EXPECT_FALSE(volume.sampleAt(PhVector3f(0.0f, 0.0f, 1.0f)));

  const PhMesh3d mesh = volume.mesh();
  ASSERT_TRUE(mesh.isValid());
  const auto vertices = verticesOf(mesh);
  const auto indices = indicesOf(mesh);
  ASSERT_GT(indices.size(), 300u);
  for (const PhMesh3d::Vertex &vertex : vertices) {
    EXPECT_NEAR(vertex.position.z(), 2.0f, 0.015f);
    EXPECT_LT(vertex.normal.z(), -0.9f);
    EXPECT_NEAR(vertex.color.r, 0.8f, 0.01f);
  }
  // Every triangle wound to face the sensor: (b - a) x (c - a) is out. And
  // no holes: the middle of the wall, a metre square, is covered once.
  double middle = 0.0;
  for (size_t t = 0; t < indices.size(); t += 3) {
    const Eigen::Vector3f a = vertices[indices[t]].position.toEigen();
    const Eigen::Vector3f b = vertices[indices[t + 1]].position.toEigen();
    const Eigen::Vector3f c = vertices[indices[t + 2]].position.toEigen();
    const Eigen::Vector3f n = (b - a).cross(c - a);
    EXPECT_LT(n.z(), 0.0f) << t;
    const Eigen::Vector3f centre = (a + b + c) / 3.0f;
    if (std::abs(centre.x()) < 0.5f && std::abs(centre.y()) < 0.5f)
      middle += 0.5 * n.norm();
  }
  EXPECT_NEAR(middle, 1.0, 0.05);
}

// One reading is off by its noise; many average it out.
TEST(PhTsdfVolume, ManyNoisyReadingsMakeOneSmoothSurface) {
  PhTsdfVolume volume(0.04f);
  std::mt19937 random(7);
  for (int i = 0; i < 30; ++i) {
    const PhMatrix4f pose =
        poseAt(0.01f * (i % 5), 0.0f, 0.02f * (i % 3), 2.0f * (i % 7) - 6.0f);
    volume.integrate(wallSeenFrom(pose, 2.0f, 0.02f, random), pose);
  }
  const auto vertices = verticesOf(volume.mesh(5));
  ASSERT_GT(vertices.size(), 100u);
  double squares = 0.0;
  for (const PhMesh3d::Vertex &vertex : vertices)
    squares += std::pow(vertex.position.z() - 2.0f, 2);
  EXPECT_LT(std::sqrt(squares / vertices.size()), 0.006);
}

// A room seen from its middle, turning round: its walls, floor and ceiling,
// each facing in.
TEST(PhTsdfVolume, ARoomSeenFromInsideFacesIn) {
  constexpr float kHalf = 1.5f;
  constexpr float kHeight = 2.4f;
  PhTsdfVolume volume(0.05f);
  for (int turn = 0; turn < 12; ++turn) {
    const PhMatrix4f pose = poseAt(0.1f, 1.2f, -0.1f, turn * 30.0f);
    const Eigen::Matrix4f m = pose.toEigen();
    std::vector<PhPointCloud::Point> points;
    for (int i = -30; i <= 30; ++i)
      for (int j = -30; j <= 30; ++j) {
        const Eigen::Vector3f local(i * 0.04f, j * 0.04f, 1.0f);
        const Eigen::Vector3f dir = m.block<3, 3>(0, 0) * local;
        const Eigen::Vector3f from = m.block<3, 1>(0, 3);
        const float lo[3] = {-kHalf, 0.0f, -kHalf};
        const float hi[3] = {kHalf, kHeight, kHalf};
        float nearest = 1e9f;
        for (int axis = 0; axis < 3; ++axis)
          if (std::abs(dir[axis]) > 1e-6f)
            nearest = std::min(
                nearest, ((dir[axis] > 0 ? hi[axis] : lo[axis]) - from[axis]) /
                             dir[axis]);
        points.push_back({PhVector3f(local * nearest), PhColor::White, 0.0f});
      }
    PhPointCloud cloud;
    cloud.setPoints(points);
    volume.integrate(cloud, pose);
  }
  const PhMesh3d mesh = volume.mesh();
  const auto vertices = verticesOf(mesh);
  ASSERT_GT(vertices.size(), 1000u);
  int facingIn = 0;
  for (const PhMesh3d::Vertex &vertex : vertices) {
    const PhVector3f &p = vertex.position;
    const float off = std::min({std::abs(std::abs(p.x()) - kHalf),
                                std::abs(std::abs(p.z()) - kHalf),
                                std::abs(p.y()), std::abs(p.y() - kHeight)});
    EXPECT_LT(off, 0.03f) << p.transpose();
    const Eigen::Vector3f towardsMiddle =
        Eigen::Vector3f(0.0f, kHeight / 2, 0.0f) - p.toEigen();
    facingIn += vertex.normal.toEigen().dot(towardsMiddle) > 0.0f;
  }
  EXPECT_EQ(facingIn, static_cast<int>(vertices.size()));
}

TEST(PhTsdfVolume, ALoneReadingMakesNoSurface) {
  PhTsdfVolume volume(0.05f);
  PhPointCloud one;
  one.setPoints({{PhVector3f(0.0f, 0.0f, 1.0f), PhColor::White, 0.0f}});
  volume.integrate(one, PhMatrix4f::Identity());
  EXPECT_FALSE(volume.empty());
  EXPECT_FALSE(volume.mesh().isValid());
  volume.clear();
  EXPECT_TRUE(volume.empty());
}
