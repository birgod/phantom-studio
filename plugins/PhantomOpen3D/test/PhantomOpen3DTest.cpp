#include <codec/3d/PhGltfWriter.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <cv/PhMapAlignment.hpp>
#include <cv/PhMapChanges.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include "PhOpen3DProviders.hpp"
#include "PhTestProviders.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr float kDegrees = 3.14159265358979f / 180.0f;

PhPointCloud cloudOf(const std::vector<Eigen::Vector3f> &at,
                     const PhColor &colour = PhColor::White) {
  std::vector<PhPointCloud::Point> points;
  for (const Eigen::Vector3f &p : at)
    points.push_back({PhVector3f(p), colour, 0.0f});
  PhPointCloud cloud;
  cloud.setPoints(points);
  return cloud;
}

std::vector<Eigen::Vector3f> sphere(int count, float radius, unsigned seed) {
  std::mt19937 random(seed);
  std::normal_distribution<float> any;
  std::vector<Eigen::Vector3f> out;
  for (int i = 0; i < count; ++i)
    out.push_back(
        Eigen::Vector3f(any(random), any(random), any(random)).normalized() *
        radius);
  return out;
}

// A room's corner with boxes of three sizes in it: no turn of it looks like
// another. Sampled at random, `count` points over its surfaces.
std::vector<Eigen::Vector3f> corner(int count, unsigned seed) {
  struct Face {
    Eigen::Vector3f origin, u, v;
  };
  std::vector<Face> faces = {
      {{0, 0, 0}, {4, 0, 0}, {0, 0, 4}},    // floor
      {{0, 0, 0}, {4, 0, 0}, {0, 2.5f, 0}}, // wall along x
      {{0, 0, 0}, {0, 0, 4}, {0, 2.5f, 0}}, // wall along z
  };
  auto box = [&](Eigen::Vector3f at, Eigen::Vector3f size) {
    const Eigen::Vector3f x(size.x(), 0, 0), y(0, size.y(), 0),
        z(0, 0, size.z());
    faces.push_back({at + y, x, z}); // top
    faces.push_back({at, x, y});     // front
    faces.push_back({at + z, x, y}); // back
    faces.push_back({at, z, y});     // left
    faces.push_back({at + x, z, y}); // right
  };
  box({0.6f, 0, 0.5f}, {0.8f, 0.5f, 0.4f});
  box({2.2f, 0, 1.4f}, {0.4f, 1.1f, 0.4f});
  box({1.0f, 0, 2.6f}, {1.2f, 0.3f, 0.7f});
  std::vector<float> areas;
  for (const Face &f : faces)
    areas.push_back(f.u.cross(f.v).norm());
  std::mt19937 random(seed);
  std::discrete_distribution<int> which(areas.begin(), areas.end());
  std::uniform_real_distribution<float> along(0.0f, 1.0f);
  std::vector<Eigen::Vector3f> out;
  for (int i = 0; i < count; ++i) {
    const Face &f = faces[size_t(which(random))];
    out.push_back(f.origin + f.u * along(random) + f.v * along(random));
  }
  return out;
}

std::vector<Eigen::Vector3f> verticesOf(const PhMesh3d &mesh) {
  std::vector<Eigen::Vector3f> out(mesh.getVertexCount());
  const auto *v =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh.getVertexData().data());
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = v[i].position.toEigen();
  return out;
}

std::vector<uint32_t> indicesOf(const PhMesh3d &mesh) {
  std::vector<uint32_t> out(mesh.getIndexCount());
  std::memcpy(out.data(), mesh.getIndexData().data(),
              out.size() * sizeof(uint32_t));
  return out;
}

} // namespace

// Poisson through points on a ball, told where it was seen from: a closed
// surface on the ball, every triangle facing out as the engine's front does.
TEST(PhOpen3DSurface, PoissonWrapsABallFacingOut) {
  const PhPointCloud points =
      cloudOf(sphere(20000, 1.0f, 3), PhColor(0.8f, 0.3f, 0.2f, 1.0f));
  PhSurfaceSettings settings;
  settings.method = "Open3D Poisson";
  settings.depth = 7;
  settings.trim = 0.0f;
  // Six places around it, as photos taken from all sides: some points face
  // none of them squarely.
  for (int axis = 0; axis < 3; ++axis)
    for (float side : {-3.0f, 3.0f}) {
      Eigen::Vector3f at = Eigen::Vector3f::Zero();
      at[axis] = side;
      settings.viewpoints.push_back(PhVector3f(at));
    }
  PhMesh3d mesh;
  std::string error;
  ASSERT_TRUE(
      PhOpen3DSurfaceProvider().build(points, settings, {}, mesh, error))
      << error;
  const auto vertices = verticesOf(mesh);
  const auto indices = indicesOf(mesh);
  ASSERT_GT(indices.size(), 3000u);
  float worst = 0.0f;
  for (const Eigen::Vector3f &v : vertices)
    worst = std::max(worst, std::abs(v.norm() - 1.0f));
  EXPECT_LT(worst, 0.03f);
  size_t out = 0;
  for (size_t t = 0; t + 2 < indices.size(); t += 3) {
    const Eigen::Vector3f &a = vertices[indices[t]],
                          &b = vertices[indices[t + 1]],
                          &c = vertices[indices[t + 2]];
    out += (b - a).cross(c - a).dot(a + b + c) > 0.0f;
  }
  // All but the slivers whose area rounds to nothing.
  EXPECT_GE(out, indices.size() / 3 * 999 / 1000);
  // Coloured from the points.
  const auto *first =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh.getVertexData().data());
  EXPECT_NEAR(first->color.r, 0.8f, 0.02f);
  EXPECT_NEAR(first->color.g, 0.3f, 0.02f);
}

// Strays far from the rest are left out first: the surface stays the ball's
// size rather than reaching out to them.
TEST(PhOpen3DSurface, StraysAreLeftOut) {
  std::vector<Eigen::Vector3f> points = sphere(20000, 1.0f, 6);
  for (const Eigen::Vector3f &far : sphere(12, 4.0f, 7))
    points.push_back(far);
  PhSurfaceSettings settings;
  settings.depth = 7;
  settings.trim = 0.0f;
  settings.viewpoints = {PhVector3f(0.0f, 3.0f, 0.0f),
                         PhVector3f(0.0f, -3.0f, 0.0f)};
  PhMesh3d mesh;
  std::string error;
  ASSERT_TRUE(PhOpen3DSurfaceProvider().build(cloudOf(points), settings, {},
                                              mesh, error))
      << error;
  for (const Eigen::Vector3f &v : verticesOf(mesh))
    ASSERT_LT(v.norm(), 1.1f);
}

// Trim cuts away the most made up: a half ball closed by Poisson loses its
// lid, and nothing is left beyond the points.
TEST(PhOpen3DSurface, PoissonTrimCutsWhatWasNeverSeen) {
  std::vector<Eigen::Vector3f> half;
  for (const Eigen::Vector3f &p : sphere(20000, 1.0f, 4))
    if (p.y() > 0.0f)
      half.push_back(p);
  const PhPointCloud points = cloudOf(half);
  PhSurfaceSettings settings;
  settings.depth = 7;
  settings.viewpoints = {PhVector3f(0.0f, 3.0f, 0.0f)};
  PhMesh3d full, trimmed;
  std::string error;
  settings.trim = 0.0f;
  ASSERT_TRUE(
      PhOpen3DSurfaceProvider().build(points, settings, {}, full, error));
  settings.trim = 0.2f;
  ASSERT_TRUE(
      PhOpen3DSurfaceProvider().build(points, settings, {}, trimmed, error));
  EXPECT_LT(trimmed.getVertexCount(), full.getVertexCount() * 9 / 10);
  for (const Eigen::Vector3f &v : verticesOf(trimmed))
    ASSERT_GT(v.y(), -0.1f);
}

// Ball pivoting joins only the points: a wavy sheet comes out a wavy sheet,
// every vertex one of the points.
TEST(PhOpen3DSurface, BallPivotingJoinsThePoints) {
  std::vector<Eigen::Vector3f> sheet;
  for (int z = 0; z < 60; ++z)
    for (int x = 0; x < 60; ++x)
      sheet.emplace_back(0.02f * x, 0.05f * std::sin(0.2f * x),
                         0.02f * z + 0.003f * (x % 3));
  PhSurfaceSettings settings;
  settings.method = "Open3D Ball Pivoting";
  settings.viewpoints = {PhVector3f(0.6f, 2.0f, 0.6f)};
  PhMesh3d mesh;
  std::string error;
  ASSERT_TRUE(PhOpen3DSurfaceProvider().build(cloudOf(sheet), settings, {},
                                              mesh, error))
      << error;
  EXPECT_GT(mesh.getIndexCount() / 3, 3000u);
  for (const Eigen::Vector3f &v : verticesOf(mesh)) {
    const float x = std::round(v.x() / 0.02f) * 0.02f;
    ASSERT_NEAR(v.y(), 0.05f * std::sin(0.2f * x / 0.02f), 1e-4f);
  }
}

// Two scans of a corner taken apart -- the second sees only half of it,
// turned and moved, noisy -- found in each other from nothing.
class PhOpen3DRegistrationWays : public ::testing::TestWithParam<const char *> {
};

TEST_P(PhOpen3DRegistrationWays, FindsAPartialScanFromNothing) {
  const std::vector<Eigen::Vector3f> target = corner(60000, 1);
  Eigen::Matrix4f moved = Eigen::Matrix4f::Identity();
  moved.topLeftCorner<3, 3>() =
      (Eigen::AngleAxisf(35.0f * kDegrees, Eigen::Vector3f::UnitY()) *
       Eigen::AngleAxisf(10.0f * kDegrees, Eigen::Vector3f::UnitX()))
          .toRotationMatrix();
  moved.topRightCorner<3, 1>() = Eigen::Vector3f(1.2f, 0.3f, -0.8f);
  std::mt19937 random(2);
  std::normal_distribution<float> noise(0.0f, 0.003f);
  std::vector<Eigen::Vector3f> source;
  for (const Eigen::Vector3f &p : corner(60000, 7))
    if (p.x() < 2.6f) {
      const Eigen::Vector3f n(noise(random), noise(random), noise(random));
      source.push_back(moved.topLeftCorner<3, 3>() * (p + n) +
                       moved.topRightCorner<3, 1>());
    }
  PhRegistrationSettings settings;
  settings.method = GetParam();
  settings.voxel = 0.05f;
  PhRegistration found;
  std::string error;
  const auto began = std::chrono::steady_clock::now();
  ASSERT_TRUE(PhOpen3DRegistrationProvider().align(
      cloudOf(source), cloudOf(target), settings, {}, found, error))
      << error;
  const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - began)
                        .count();
  std::printf("%s: fitness %.3f, rmse %.4f m, %.0f ms\n", GetParam(),
              found.fitness, found.rmse, ms);
  EXPECT_TRUE(found.found);
  EXPECT_GT(found.fitness, 0.6f);
  // Source -> target undoes the move.
  const Eigen::Matrix4f off = found.transform.toEigen() * moved;
  const float angle =
      std::acos(std::clamp((off.topLeftCorner<3, 3>().trace() - 1.0f) * 0.5f,
                           -1.0f, 1.0f)) /
      kDegrees;
  EXPECT_LT(angle, 0.5f);
  EXPECT_LT((off.topRightCorner<3, 1>().norm()), 0.01f);
}

INSTANTIATE_TEST_SUITE_P(Ways, PhOpen3DRegistrationWays,
                         ::testing::Values("Open3D RANSAC",
                                           "Open3D Fast Global"));

// A ball is nowhere in a corner: not found, and that is not an error.
TEST(PhOpen3DRegistration, WhatIsNotThereIsNotFound) {
  PhRegistrationSettings settings;
  settings.voxel = 0.05f;
  PhRegistration found;
  std::string error;
  ASSERT_TRUE(PhOpen3DRegistrationProvider().align(
      cloudOf(sphere(5000, 0.3f, 5)), cloudOf(corner(30000, 1)), settings, {},
      found, error))
      << error;
  std::printf("nothing there: fitness %.3f, rmse %.4f\n", found.fitness,
              found.rmse);
  EXPECT_FALSE(found.found);
}

// Told to stop, it stops: false, and no error to report.
TEST(PhOpen3D, StopsWhenAsked) {
  std::stop_source stop;
  stop.request_stop();
  PhRegistration found;
  PhMesh3d mesh;
  std::string error;
  EXPECT_FALSE(PhOpen3DRegistrationProvider().align(
      cloudOf(corner(5000, 1)), cloudOf(corner(5000, 2)), {}, stop.get_token(),
      found, error));
  EXPECT_FALSE(PhOpen3DSurfaceProvider().build(
      cloudOf(sphere(5000, 1.0f, 1)), {}, stop.get_token(), mesh, error));
  EXPECT_TRUE(error.empty()) << error;
}

// ── Another day ──────────────────────────────────────────────────────────

namespace {

// A room 5 m by 4 m, 2.5 m high, floor at y = 0, and what stands in it.
struct Box {
  Eigen::Vector3f low, high;
};
// The room stands off the maps' 5 cm grid. A surface exactly on a voxel
// boundary lands on one side of it or the other with the last bit of rounding
// (aarch64 fuses multiplies and adds), and the map changes with it.
const Eigen::Vector3f kOffGrid(0.017f, 0.013f, 0.021f);
Box offGrid(const Eigen::Vector3f &low, const Eigen::Vector3f &high) {
  return {low + kOffGrid, high + kOffGrid};
}
const Box kRoom = offGrid({-2.5f, 0.0f, -2.0f}, {2.5f, 2.5f, 2.0f});
const Box kTable = offGrid({1.0f, 0.0f, 0.5f}, {2.2f, 0.75f, 1.3f});
const Box kShelf = offGrid({-2.3f, 0.0f, -1.8f}, {-1.5f, 1.8f, -1.4f});
const Box kSofa = offGrid({-2.2f, 0.0f, 0.6f}, {-1.4f, 0.8f, 1.8f});
const Box kChair = offGrid({0.8f, 0.0f, -1.2f}, {1.3f, 0.9f, -0.7f});
const Box kCrate = offGrid({-0.6f, 0.0f, -0.3f}, {-0.1f, 0.5f, 0.2f});

PhCameraIntrinsics lens() {
  return PhCameraIntrinsics::fromFovY(200, 150, 1.0f);
}

Eigen::Matrix4f poseAt(Eigen::Vector3f at, float yaw, float pitch) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  m.topLeftCorner<3, 3>() =
      (Eigen::AngleAxisf(yaw * kDegrees, Eigen::Vector3f::UnitY()) *
       Eigen::AngleAxisf(pitch * kDegrees, Eigen::Vector3f::UnitX()))
          .toRotationMatrix();
  m.topRightCorner<3, 1>() = at;
  return m;
}

// What a depth camera at `pose` (its scene axes -> the room) measures.
PhImage depthOf(const Eigen::Matrix4f &pose, const std::vector<Box> &boxes) {
  const PhCameraIntrinsics k = lens();
  PhImage depth(k.width, k.height, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  const Eigen::Vector3f from = pose.topRightCorner<3, 1>();
  const Eigen::Vector3f &lo = kRoom.low, &hi = kRoom.high;
  for (int v = 0; v < k.height; ++v)
    for (int u = 0; u < k.width; ++u) {
      const PhVector3f o = k.deproject(float(u), float(v), 1.0f);
      const Eigen::Vector3f dir =
          pose.topLeftCorner<3, 3>() * Eigen::Vector3f(o.x(), -o.y(), 1.0f);
      float nearest = 1e9f;
      for (int a = 0; a < 3; ++a)
        if (std::abs(dir[a]) > 1e-6f)
          nearest = std::min(nearest,
                             ((dir[a] > 0 ? hi[a] : lo[a]) - from[a]) / dir[a]);
      for (const Box &box : boxes) {
        float t0 = 0.0f, t1 = 1e9f;
        for (int a = 0; a < 3; ++a) {
          if (std::abs(dir[a]) < 1e-9f) {
            if (from[a] < box.low[a] || from[a] > box.high[a])
              t0 = 1e9f;
            continue;
          }
          const float ta = (box.low[a] - from[a]) / dir[a];
          const float tb = (box.high[a] - from[a]) / dir[a];
          t0 = std::max(t0, std::min(ta, tb));
          t1 = std::min(t1, std::max(ta, tb));
        }
        if (t0 <= t1 && t0 > 0.0f)
          nearest = std::min(nearest, t0);
      }
      values[v * k.width + u] = nearest;
    }
  return depth;
}

// Walked round with the camera in hand, 1.4 m up and looking down a little.
std::vector<Eigen::Matrix4f> byHand() {
  std::vector<Eigen::Matrix4f> poses;
  for (int i = 0; i < 12; ++i)
    poses.push_back(poseAt({0.3f, 1.4f, 0.2f}, i * 30.0f, 20.0f));
  return poses;
}

// Driven round on a robot, 0.4 m up and looking ahead, from two places.
std::vector<Eigen::Matrix4f> byRobot() {
  std::vector<Eigen::Matrix4f> poses;
  for (const Eigen::Vector3f at :
       {Eigen::Vector3f(-0.5f, 0.4f, -0.6f), Eigen::Vector3f(0.6f, 0.4f, 0.0f)})
    for (int i = 0; i < 12; ++i)
      poses.push_back(poseAt(at, i * 30.0f + 15.0f, 0.0f));
  return poses;
}

} // namespace

// Mapped by hand one day; the next, a robot -- a metre lower, starting
// somewhere else, its map turned and moved from the first -- maps it again
// with the chair gone and a crate brought in. The first day's map is found in
// the robot's from nothing, kept upright, and the two changes are told.
TEST(PhOpen3DRegistration, FindsYesterdaysMapInTodaysAndWhatChanged) {
  const std::vector<Box> before = {kTable, kShelf, kSofa, kChair};
  const std::vector<Box> after = {kTable, kShelf, kSofa, kCrate};

  PhMapChangeDetector saved;
  for (const Eigen::Matrix4f &pose : byHand())
    saved.learn(depthOf(pose, before), lens(), PhMatrix4f(pose));
  saved.finishLearning(1);

  // Today's map -> the room (the saved map's frame).
  const Eigen::Matrix4f todayToSaved = poseAt({1.3f, 0.0f, -0.7f}, 65.0f, 0.0f);
  const Eigen::Matrix4f savedToToday = todayToSaved.inverse();
  PhMapChangeDetector today;
  for (const Eigen::Matrix4f &pose : byRobot())
    today.learn(depthOf(pose, after), lens(),
                PhMatrix4f(Eigen::Matrix4f(savedToToday * pose)));
  today.finishLearning(1);

  auto cloud = [](const std::vector<PhVector3f> &points) {
    std::vector<Eigen::Vector3f> at;
    for (const PhVector3f &p : points)
      at.emplace_back(p.x(), p.y(), p.z());
    return cloudOf(at);
  };
  PhTestProviders providers;
  providers.add<PhRegistrationProvider>(
      std::make_shared<PhOpen3DRegistrationProvider>());
  // Three times the maps' own 5 cm: at it, each point's neighbourhood is
  // too thin to tell a place by (found 90 degrees off).
  PhRegistrationSettings settings;
  settings.voxel = 0.15f;
  settings.upright = true;
  PhRegistration found;
  std::string error;
  const auto began = std::chrono::steady_clock::now();
  ASSERT_TRUE(phAlignPointClouds(cloud(today.reference()),
                                 cloud(saved.reference()), settings, {}, found,
                                 error))
      << error;
  std::printf("today %zu points, saved %zu: fitness %.3f, rmse %.4f m, "
              "%.0f ms\n",
              today.reference().size(), saved.reference().size(), found.fitness,
              found.rmse,
              std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - began)
                  .count());
  const Eigen::Matrix4f off =
      todayToSaved.inverse() * found.transform.toEigen();
  ASSERT_TRUE(found.found);
  const float angle =
      std::acos(std::clamp((off.topLeftCorner<3, 3>().trace() - 1.0f) * 0.5f,
                           -1.0f, 1.0f)) /
      kDegrees;
  EXPECT_LT(angle, 1.0f);
  EXPECT_LT((off.topRightCorner<3, 1>().norm()), 0.03f);

  // Held up to the saved map where it was found: the chair is removed and the
  // crate added. The floor the hand-held camera never saw (at its feet) is no
  // change; what is left is a sliver of the table's front, low down, that it
  // did not see either -- a map of points cannot tell that from a thing.
  PhMapChangeDetector changes;
  changes.setReference(saved.reference());
  for (int times = 0; times < 3; ++times)
    for (const Eigen::Matrix4f &pose : byRobot())
      changes.observe(depthOf(pose, after), lens(),
                      PhMatrix4f(Eigen::Matrix4f(found.transform.toEigen() *
                                                 savedToToday * pose)));
  const auto within = [](const PhObject3d &thing, const Box &box) {
    const Eigen::Vector3f c = thing.centre.toEigen();
    return (c.array() > box.low.array() - 0.15f).all() &&
           (c.array() < box.high.array() + 0.15f).all();
  };
  size_t inCrate = 0, stray = 0;
  int removed = 0;
  for (const PhObject3d &thing : changes.things()) {
    std::printf("%s at %.2f %.2f %.2f, %zu voxels\n",
                thing.label == PhMapChangeDetector::kAdded ? "added"
                                                           : "removed",
                thing.centre.x(), thing.centre.y(), thing.centre.z(),
                thing.points.size());
    if (thing.label == PhMapChangeDetector::kRemoved) {
      EXPECT_TRUE(within(thing, kChair));
      ++removed;
    } else if (within(thing, kCrate)) {
      inCrate += thing.points.size();
    } else {
      stray = std::max(stray, thing.points.size());
    }
  }
  EXPECT_EQ(removed, 1);
  EXPECT_GT(inCrate, 60u);
  EXPECT_LT(stray, 10u);
}

// ── A map that bends ─────────────────────────────────────────────────────

namespace {

// A hall 12 m along x, 4 m across, 2.5 m high, things standing along it.
constexpr float kHallX = 6.0f, kHallZ = 2.0f;
const std::vector<Box> kHallThings = {
    {{-5.5f, 0.0f, 1.2f}, {-4.7f, 1.6f, 1.9f}},    // shelf
    {{-2.6f, 0.0f, -1.9f}, {-1.4f, 0.75f, -1.1f}}, // table
    {{-0.4f, 0.0f, 1.0f}, {0.6f, 0.9f, 1.8f}},     // sofa
    {{2.2f, 0.0f, -1.9f}, {2.8f, 1.2f, -1.4f}},    // cabinet
    {{4.8f, 0.0f, 0.9f}, {5.6f, 0.5f, 1.8f}},      // bench
};
const Box kHallChair{{3.6f, 0.0f, 0.6f}, {4.1f, 0.9f, 1.1f}};
const Box kHallCrate{{-3.8f, 0.0f, 0.3f}, {-3.3f, 0.5f, 0.8f}};

PhImage hallDepth(const Eigen::Matrix4f &pose, const std::vector<Box> &boxes) {
  const PhCameraIntrinsics k = lens();
  PhImage depth(k.width, k.height, PhPixelFormat::R32F);
  auto *values = reinterpret_cast<float *>(depth.data());
  const Eigen::Vector3f from = pose.topRightCorner<3, 1>();
  const float lo[3] = {-kHallX, 0.0f, -kHallZ}, hi[3] = {kHallX, 2.5f, kHallZ};
  for (int v = 0; v < k.height; ++v)
    for (int u = 0; u < k.width; ++u) {
      const PhVector3f o = k.deproject(float(u), float(v), 1.0f);
      const Eigen::Vector3f dir =
          pose.topLeftCorner<3, 3>() * Eigen::Vector3f(o.x(), -o.y(), 1.0f);
      float nearest = 1e9f;
      for (int a = 0; a < 3; ++a)
        if (std::abs(dir[a]) > 1e-6f)
          nearest = std::min(nearest,
                             ((dir[a] > 0 ? hi[a] : lo[a]) - from[a]) / dir[a]);
      for (const Box &box : boxes) {
        float t0 = 0.0f, t1 = 1e9f;
        for (int a = 0; a < 3; ++a) {
          if (std::abs(dir[a]) < 1e-9f) {
            if (from[a] < box.low[a] || from[a] > box.high[a])
              t0 = 1e9f;
            continue;
          }
          const float ta = (box.low[a] - from[a]) / dir[a];
          const float tb = (box.high[a] - from[a]) / dir[a];
          t0 = std::max(t0, std::min(ta, tb));
          t1 = std::min(t1, std::max(ta, tb));
        }
        if (t0 <= t1 && t0 > 0.0f)
          nearest = std::min(nearest, t0);
      }
      // A depth camera sees 4 m.
      values[v * k.width + u] = nearest < 4.0f ? nearest : 0.0f;
    }
  return depth;
}

// Stops along the hall, looking four ways at each, `height` up.
std::vector<Eigen::Matrix4f> alongTheHall(float height, float pitch) {
  std::vector<Eigen::Matrix4f> poses;
  for (float x = -5.0f; x <= 5.01f; x += 1.0f)
    for (int i = 0; i < 4; ++i)
      poses.push_back(poseAt({x, height, 0.0f}, i * 90.0f + 45.0f, pitch));
  return poses;
}

// Today's SLAM drifted: what it says of a place (and of the camera there)
// turns a degree more for each metre along x, and the whole is turned and
// moved from the first day's. Each look is rigid, as a keyframe's is.
Eigen::Matrix4f drifted(const Eigen::Matrix4f &truePose) {
  const Eigen::Matrix4f start = poseAt({0.8f, 0.0f, -0.5f}, 30.0f, 0.0f);
  const Eigen::Matrix4f bend =
      poseAt({0.0f, 0.0f, 0.0f}, 1.0f * truePose(0, 3), 0.0f);
  return start * bend * truePose;
}

} // namespace

// Mapped by hand along a hall one day; the next, a robot drives it again,
// its SLAM drifting a degree a metre. No one turn and shift lays one map on
// the other -- aligned once as a whole, the ends are half a metre apart and
// thousands of voxels look changed. Kept aligned around the camera as it
// goes, only the chair taken and the crate brought are (and a few dozen
// voxels).
TEST(PhOpen3DRegistration, FollowsAMapThatBends) {
  const std::vector<Box> before = [] {
    auto boxes = kHallThings;
    boxes.push_back(kHallChair);
    return boxes;
  }();
  const std::vector<Box> after = [] {
    auto boxes = kHallThings;
    boxes.push_back(kHallCrate);
    return boxes;
  }();
  PhMapChangeDetector saved;
  for (const Eigen::Matrix4f &pose : alongTheHall(1.4f, 20.0f))
    saved.learn(hallDepth(pose, before), lens(), PhMatrix4f(pose));
  saved.finishLearning(1);
  const auto robot = alongTheHall(0.4f, 0.0f);
  PhMapChangeDetector today;
  for (const Eigen::Matrix4f &pose : robot)
    today.learn(hallDepth(pose, after), lens(),
                PhMatrix4f(Eigen::Matrix4f(drifted(pose))));
  today.finishLearning(1);

  PhTestProviders providers;
  providers.add<PhRegistrationProvider>(
      std::make_shared<PhOpen3DRegistrationProvider>());

  struct Outcome {
    float worstOff = 0.0f; // metres, the camera's place
    size_t strayVoxels = 0;
    bool chair = false, crate = false;
  };
  // A radius below 0: no aligner, but the one turn and shift that is right
  // at the hall's middle, everywhere -- the best that aligning the whole can
  // do. (Searching the whole instead finds different answers run to run.)
  const auto walk = [&](float radius) {
    PhMapAligner aligner;
    aligner.options.radius = radius;
    aligner.setReference(saved.reference());
    PhMapChangeDetector changes;
    changes.setReference(saved.reference());
    Outcome outcome;
    std::string error;
    for (size_t i = 0; i < robot.size(); i += 4) {
      // At each stop: a step of the aligner, then the four looks.
      const Eigen::Matrix4f where = drifted(robot[i]);
      const PhVector3f cameraAt(where(0, 3), where(1, 3), where(2, 3));
      Eigen::Matrix4f toSaved = drifted(Eigen::Matrix4f::Identity()).inverse();
      if (radius >= 0.0f) {
        EXPECT_TRUE(aligner.step(today.reference(), cameraAt, {}, error))
            << error;
        if (!aligner.alignment())
          continue;
        toSaved = aligner.alignment()->transform.toEigen();
      }
      const Eigen::Vector3f placed = (toSaved * where).topRightCorner<3, 1>() -
                                     robot[i].topRightCorner<3, 1>();
      outcome.worstOff = std::max(outcome.worstOff, placed.norm());
      for (int look = 0; look < 4; ++look)
        for (int times = 0; times < 2; ++times)
          changes.observe(
              hallDepth(robot[i + look], after), lens(),
              PhMatrix4f(Eigen::Matrix4f(toSaved * drifted(robot[i + look]))));
    }
    const auto within = [](const PhObject3d &thing, const Box &box) {
      const Eigen::Vector3f c = thing.centre.toEigen();
      return (c.array() > box.low.array() - 0.2f).all() &&
             (c.array() < box.high.array() + 0.2f).all();
    };
    for (const PhObject3d &thing : changes.things()) {
      if (thing.label == PhMapChangeDetector::kRemoved &&
          within(thing, kHallChair))
        outcome.chair = true;
      else if (thing.label == PhMapChangeDetector::kAdded &&
               within(thing, kHallCrate))
        outcome.crate = true;
      else
        outcome.strayVoxels += thing.points.size();
    }
    std::printf("radius %.0f m: %d finds, %d follows, camera at most %.2f m "
                "off, chair %d, crate %d, %zu stray voxels\n",
                radius, aligner.finds(), aligner.follows(), outcome.worstOff,
                outcome.chair, outcome.crate, outcome.strayVoxels);
    return outcome;
  };

  const Outcome whole = walk(-1.0f);
  // Around 4 m (the asset's default; 2 m of a hall this narrow is too
  // little to hold it: 1400 stray voxels). At the hall's end the camera is
  // still 0.2 m off: what is around it lies all to one side, and the pick
  // is random (macOS has reached 0.25).
  const Outcome around = walk(4.0f);
  EXPECT_GT(whole.worstOff, 0.4f); // the bend is there to be followed
  EXPECT_LT(around.worstOff, 0.3f);
  EXPECT_TRUE(around.chair);
  EXPECT_TRUE(around.crate);
  EXPECT_LT(around.strayVoxels, 100u);
  EXPECT_LT(around.strayVoxels * 10, whole.strayVoxels);
}

// PHANTOM_ALIGN="<today's map .ply>,<a saved one .ply>" (maps a SLAM made,
// y up, 5 cm voxels: PhantomRTABMapTest's PHANTOM_SLAM_SAVE) finds the saved
// one in today's as a Change Detector does -- at three and five times the
// voxel, which must agree -- and prints the move for PHANTOM_SLAM_MOVE.
TEST(PhOpen3DRegistration, AlignsTwoSavedMaps) {
  const char *given = std::getenv("PHANTOM_ALIGN");
  if (!given)
    GTEST_SKIP() << "PHANTOM_ALIGN is not set";
  const std::string both(given);
  const size_t comma = both.find(',');
  ASSERT_NE(comma, std::string::npos);
  PhPointCloud today, saved;
  std::string error;
  ASSERT_TRUE(PhReadPointCloud(both.substr(0, comma), today, &error)) << error;
  ASSERT_TRUE(PhReadPointCloud(both.substr(comma + 1), saved, &error)) << error;
  PhTestProviders providers;
  providers.add<PhRegistrationProvider>(
      std::make_shared<PhOpen3DRegistrationProvider>());
  std::vector<PhRegistration> found;
  for (const float times : {3.0f, 5.0f}) {
    PhRegistrationSettings settings;
    settings.voxel = 0.05f * times;
    settings.upright = true;
    PhRegistration registration;
    const auto began = std::chrono::steady_clock::now();
    ASSERT_TRUE(
        phAlignPointClouds(today, saved, settings, {}, registration, error))
        << error;
    const Eigen::Matrix4f m = registration.transform.toEigen();
    std::printf("%u vs %u points, voxel %.2f: found %d, fitness %.3f, rmse "
                "%.3f m, turn %.1f deg, at %.2f %.2f %.2f, %.0f ms\n",
                today.getPointCount(), saved.getPointCount(), settings.voxel,
                registration.found, registration.fitness, registration.rmse,
                std::atan2(m(0, 2), m(2, 2)) / kDegrees, m(0, 3), m(1, 3),
                m(2, 3),
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - began)
                    .count());
    found.push_back(registration);
  }
  const Eigen::Matrix4f d =
      found[0].transform.toEigen().inverse() * found[1].transform.toEigen();
  const bool agree =
      d.topRightCorner<3, 1>().norm() < 0.3f &&
      Eigen::AngleAxisf(Eigen::Matrix3f(d.topLeftCorner<3, 3>())).angle() <
          0.1f;
  std::printf("agree: %d\nPHANTOM_SLAM_MOVE=\"", agree);
  const Eigen::Matrix4f m = found[0].transform.toEigen();
  for (int i = 0; i < 16; ++i)
    std::printf("%s%.6f", i ? " " : "", m(i / 4, i % 4));
  std::printf("\"\n");
}

// PHANTOM_FOLLOW="<looks folder>,<today's map .ply>,<a saved map .ply>"
// (PhantomRTABMapTest's PHANTOM_SLAM_LOOKS and PHANTOM_SLAM_SAVE) holds the
// looks up to the saved map: not aligned, aligned once as a whole, and kept
// aligned around the camera; and says what each finds. Two runs of one walk
// (PHANTOM_SLAM_IMU=0 for the second) are two maps of an unchanged place
// that begin together and bend apart: whatever is found is false.
TEST(PhOpen3DRegistration, FollowsARecordedWalk) {
  const char *given = std::getenv("PHANTOM_FOLLOW");
  if (!given)
    GTEST_SKIP() << "PHANTOM_FOLLOW is not set";
  std::vector<std::string> parts;
  for (std::string rest(given);;) {
    const size_t comma = rest.find(',');
    parts.push_back(rest.substr(0, comma));
    if (comma == std::string::npos)
      break;
    rest = rest.substr(comma + 1);
  }
  ASSERT_EQ(parts.size(), 3u);
  const std::filesystem::path folder(parts[0]);
  struct Look {
    PhImage depth;
    PhCameraIntrinsics lens;
    Eigen::Matrix4f pose;
  };
  std::vector<Look> looks;
  {
    FILE *index = std::fopen((folder / "looks.txt").string().c_str(), "r");
    ASSERT_TRUE(index);
    size_t n;
    int w, h;
    float fx, fy, cx, cy;
    while (std::fscanf(index, "%zu %d %d %f %f %f %f", &n, &w, &h, &fx, &fy,
                       &cx, &cy) == 7) {
      Look look{PhImage(w, h, PhPixelFormat::R32F), {}, {}};
      look.lens.width = w;
      look.lens.height = h;
      look.lens.fx = fx;
      look.lens.fy = fy;
      look.lens.cx = cx;
      look.lens.cy = cy;
      for (int i = 0; i < 16; ++i)
        ASSERT_EQ(std::fscanf(index, "%f", &look.pose(i / 4, i % 4)), 1);
      FILE *depth = std::fopen(
          (folder / ("depth_" + std::to_string(n) + ".bin")).string().c_str(),
          "rb");
      ASSERT_TRUE(depth);
      ASSERT_EQ(
          std::fread(look.depth.data(), sizeof(float), size_t(w) * h, depth),
          size_t(w) * h);
      std::fclose(depth);
      looks.push_back(std::move(look));
    }
    std::fclose(index);
  }
  const auto points = [](const std::string &file) {
    PhPointCloud cloud;
    std::string error;
    EXPECT_TRUE(PhReadPointCloud(file, cloud, &error)) << error;
    std::vector<PhVector3f> out(cloud.getPointCount());
    for (uint32_t i = 0; i < out.size(); ++i)
      cloud.readPosition(i, out[i]);
    return out;
  };
  const std::vector<PhVector3f> today = points(parts[1]);
  const std::vector<PhVector3f> saved = points(parts[2]);
  PhTestProviders providers;
  providers.add<PhRegistrationProvider>(
      std::make_shared<PhOpen3DRegistrationProvider>());

  // -1: not aligned at all.
  for (const float radius : {-1.0f, 0.0f, 4.0f}) {
    PhMapAligner aligner;
    aligner.options.radius = radius;
    aligner.setReference(saved);
    PhMapChangeDetector changes;
    changes.setReference(saved);
    std::optional<Eigen::Vector3f> steppedAt;
    size_t compared = 0;
    std::string error;
    const auto began = std::chrono::steady_clock::now();
    for (const Look &look : looks) {
      const Eigen::Vector3f at = look.pose.topRightCorner<3, 1>();
      Eigen::Matrix4f toSaved = Eigen::Matrix4f::Identity();
      if (radius >= 0.0f) {
        // As the asset steps: once the camera has gone a quarter metre.
        if (!steppedAt || (at - *steppedAt).norm() >= 0.25f ||
            aligner.searching()) {
          steppedAt = at;
          ASSERT_TRUE(aligner.step(today, PhVector3f(at), {}, error)) << error;
        }
        if (!aligner.alignment() || aligner.searching())
          continue;
        toSaved = aligner.alignment()->transform.toEigen();
      }
      changes.observe(look.depth, look.lens,
                      PhMatrix4f(Eigen::Matrix4f(toSaved * look.pose)));
      ++compared;
    }
    size_t things = 0;
    for (const PhObject3d &thing : changes.things())
      things += thing.points.size() >= 6;
    std::printf(
        "%s: %zu of %zu looks compared, %zu added and %zu removed "
        "voxels, %zu things (%d finds, %d follows, %.1f s)\n",
        radius < 0.0f    ? "not aligned"
        : radius == 0.0f ? "aligned as a whole"
                         : "aligned around the camera",
        compared, looks.size(), changes.added().size(),
        changes.removed().size(), things, aligner.finds(), aligner.follows(),
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began)
            .count());
  }
}

// PHANTOM_SURFACE="<a SLAM's map .ply>,<its looks folder>,<out .glb>"
// (PhantomRTABMapTest's PHANTOM_SLAM_SAVE and PHANTOM_SLAM_LOOKS) makes the
// map's surface as a SLAM asset with surfaceMethod "Open3D Poisson" does --
// the looks' places as viewpoints -- and says how long it took.
TEST(PhOpen3DSurface, MakesARecordedMapsSurface) {
  const char *given = std::getenv("PHANTOM_SURFACE");
  if (!given)
    GTEST_SKIP() << "PHANTOM_SURFACE is not set";
  std::vector<std::string> parts;
  for (std::string rest(given);;) {
    const size_t comma = rest.find(',');
    parts.push_back(rest.substr(0, comma));
    if (comma == std::string::npos)
      break;
    rest = rest.substr(comma + 1);
  }
  ASSERT_EQ(parts.size(), 3u);
  PhPointCloud map;
  std::string error;
  ASSERT_TRUE(PhReadPointCloud(parts[0], map, &error)) << error;
  PhSurfaceSettings settings;
  settings.method = "Open3D Poisson";
  {
    FILE *index = std::fopen(
        (std::filesystem::path(parts[1]) / "looks.txt").string().c_str(), "r");
    ASSERT_TRUE(index);
    float v[23];
    size_t n;
    while (std::fscanf(index, "%zu", &n) == 1) {
      for (float &f : v)
        if (std::fscanf(index, "%f", &f) != 1)
          break;
      // w h fx fy cx cy, then the pose row by row: x, y, z in 9, 13, 17.
      settings.viewpoints.emplace_back(v[9], v[13], v[17]);
    }
    std::fclose(index);
  }
  const PhAABB box = map.getBounds();
  const float across = (box.max - box.min).maxCoeff();
  settings.depth = std::clamp(
      static_cast<int>(std::ceil(std::log2(std::max(across, 0.1f) / 0.05f))), 6,
      10);
  settings.trim = 0.1f;
  PhMesh3d mesh;
  const auto began = std::chrono::steady_clock::now();
  ASSERT_TRUE(PhOpen3DSurfaceProvider().build(map, settings, {}, mesh, error))
      << error;
  std::printf("%u points, %zu viewpoints, %.1f m across, depth %d: %u "
              "vertices, %u triangles in %.0f ms\n",
              map.getPointCount(), settings.viewpoints.size(), across,
              settings.depth, mesh.getVertexCount(), mesh.getIndexCount() / 3,
              std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - began)
                  .count());
  std::string written;
  EXPECT_TRUE(phWriteGlb(mesh, parts[2], written)) << written;
}
