#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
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
const Box kTable{{1.0f, 0.0f, 0.5f}, {2.2f, 0.75f, 1.3f}};
const Box kShelf{{-2.3f, 0.0f, -1.8f}, {-1.5f, 1.8f, -1.4f}};
const Box kSofa{{-2.2f, 0.0f, 0.6f}, {-1.4f, 0.8f, 1.8f}};
const Box kChair{{0.8f, 0.0f, -1.2f}, {1.3f, 0.9f, -0.7f}};
const Box kCrate{{-0.6f, 0.0f, -0.3f}, {-0.1f, 0.5f, 0.2f}};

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
  const float lo[3] = {-2.5f, 0.0f, -2.0f}, hi[3] = {2.5f, 2.5f, 2.0f};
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
