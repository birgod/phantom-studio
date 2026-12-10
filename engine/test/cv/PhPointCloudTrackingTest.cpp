#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "cv/PhObjectTracking.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/range/PhRange.hpp"
#include "resource/cv/PhPointCloudTrackerResource.hpp"
#include "resource/cv/PhTrackingZoneResource.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <mutex>
#include <numbers>
#include <random>
#include <set>
#include <thread>
#include <tuple>

#include <gtest/gtest.h>

// A floor made up for the purpose, with boxes standing on it, and a depth
// camera that finds the first thing along each pixel's ray by working it out.
// The camera's axes are built here from its yaw, tilt and roll as a picture of
// what those words mean -- not through phFloorFromDevice, which is under test.
namespace {

constexpr float kPi = std::numbers::pi_v<float>;

struct Box {
  PhVector3f min;
  PhVector3f max;
};

struct World {
  std::vector<Box> boxes;
  bool floor = true;
};

struct Camera {
  PhFloorPlacement place;
  PhCameraIntrinsics lens = PhCameraIntrinsics::fromFovY(320, 240, kPi / 3.0f);
};

// The camera's right, up and forward in the floor's frame.
struct Axes {
  PhVector3f right, up, forward, origin;
};

Axes axesOf(const PhFloorPlacement &p) {
  const float y = p.yaw * kPi / 180.0f;
  const float t = p.tilt * kPi / 180.0f;
  const float r = p.roll * kPi / 180.0f;
  // Turned by yaw, looking down by tilt: forward dips, up leans forward.
  const PhVector3f right0(std::cos(y), 0.0f, -std::sin(y));
  const PhVector3f forward(std::sin(y) * std::cos(t), -std::sin(t),
                           std::cos(y) * std::cos(t));
  const PhVector3f up0(std::sin(y) * std::sin(t), std::cos(t),
                       std::cos(y) * std::sin(t));
  // Rolled with its right side up.
  Axes axes;
  axes.right = right0 * std::cos(r) + up0 * std::sin(r);
  axes.up = up0 * std::cos(r) - right0 * std::sin(r);
  axes.forward = forward;
  axes.origin = PhVector3f(p.x, p.height, p.z);
  return axes;
}

// A point in the camera's optical frame (x right, y down, z forward) put in
// the floor's.
PhVector3f onFloor(const Axes &a, const PhVector3f &optical) {
  return a.origin + a.right * optical.x() - a.up * optical.y() +
         a.forward * optical.z();
}

float axis(const PhVector3f &v, int i) {
  return i == 0 ? v.x() : i == 1 ? v.y() : v.z();
}

float hit(const World &world, const PhVector3f &from, const PhVector3f &dir) {
  float best = 0.0f;
  const auto consider = [&](float t) {
    if (t > 0.01f && (best == 0.0f || t < best))
      best = t;
  };
  if (world.floor && dir.y() < -1e-6f)
    consider(-from.y() / dir.y());
  for (const Box &box : world.boxes) {
    float near = -1e9f, far = 1e9f;
    bool missed = false;
    for (int i = 0; i < 3; ++i) {
      const float o = axis(from, i), d = axis(dir, i);
      const float low = axis(box.min, i), high = axis(box.max, i);
      if (std::abs(d) < 1e-9f) {
        if (o < low || o > high)
          missed = true;
        continue;
      }
      float t0 = (low - o) / d, t1 = (high - o) / d;
      if (t0 > t1)
        std::swap(t0, t1);
      near = std::max(near, t0);
      far = std::min(far, t1);
    }
    if (!missed && near <= far && far > 0.0f)
      consider(near > 0.0f ? near : far);
  }
  return best;
}

// Metres along the optical axis for each pixel; 0 for nothing seen.
std::vector<float> depthsOf(const World &world, const Camera &camera,
                            float noise = 0.0f,
                            std::mt19937 *random = nullptr) {
  const Axes axes = axesOf(camera.place);
  const PhCameraIntrinsics &k = camera.lens;
  std::vector<float> depths(static_cast<size_t>(k.width) * k.height, 0.0f);
  std::normal_distribution<float> grain(0.0f, 1.0f);
  for (int v = 0; v < k.height; ++v)
    for (int u = 0; u < k.width; ++u) {
      const PhVector3f ray((u - k.cx) / k.fx, (v - k.cy) / k.fy, 1.0f);
      const PhVector3f dir = onFloor(axes, ray) - axes.origin;
      // dir has an optical z of 1, so how far along it is the depth.
      float depth = hit(world, axes.origin, dir);
      if (depth > 0.0f && random)
        depth += grain(*random) * noise;
      depths[static_cast<size_t>(v) * k.width + u] = depth;
    }
  return depths;
}

PhDepthFrame depthFrameOf(const World &world, const Camera &camera) {
  PhDepthFrame frame;
  auto image = std::make_shared<PhImage>(camera.lens.width, camera.lens.height,
                                         PhPixelFormat::R32F);
  const std::vector<float> depths = depthsOf(world, camera);
  std::memcpy(image->data(), depths.data(), depths.size() * sizeof(float));
  frame.depth = std::move(image);
  frame.intrinsics = camera.lens;
  frame.minRange = 0.1f;
  frame.maxRange = 10.0f;
  return frame;
}

// The camera's view as points in its optical frame.
std::vector<PhVector3f> opticalPointsOf(const World &world,
                                        const Camera &camera,
                                        float noise = 0.0f,
                                        std::mt19937 *random = nullptr) {
  const PhCameraIntrinsics &k = camera.lens;
  const std::vector<float> depths = depthsOf(world, camera, noise, random);
  std::vector<PhVector3f> points;
  for (int v = 0; v < k.height; ++v)
    for (int u = 0; u < k.width; ++u) {
      const float d = depths[static_cast<size_t>(v) * k.width + u];
      if (d > 0.0f)
        points.emplace_back((u - k.cx) / k.fx * d, (v - k.cy) / k.fy * d, d);
    }
  return points;
}

// A camera over a floor, looking down at the middle of things at (1, 1.2).
Camera aCamera() {
  Camera camera;
  camera.place.x = 0.3f;
  camera.place.height = 1.6f;
  camera.place.z = -0.5f;
  camera.place.yaw = 20.0f;
  camera.place.tilt = 42.0f;
  camera.place.roll = 3.0f;
  return camera;
}

Box boxAt(float x, float z, float across, float height) {
  return {PhVector3f(x - 0.5f * across, 0.0f, z - 0.5f * across),
          PhVector3f(x + 0.5f * across, height, z + 0.5f * across)};
}

const PhTrackedObject *nearestTo(const std::vector<PhTrackedObject> &objects,
                                 float x, float z) {
  const PhTrackedObject *best = nullptr;
  float bestDistance = 1e9f;
  for (const PhTrackedObject &object : objects) {
    const float d =
        std::hypot(object.position.x() - x, object.position.z() - z);
    if (d < bestDistance) {
      bestDistance = d;
      best = &object;
    }
  }
  return best;
}

} // namespace

TEST(PhFloorPlacing, APointIsWhereTheCameraSawIt) {
  std::mt19937 random(7);
  std::uniform_real_distribution<float> any(-1.0f, 1.0f);
  for (int i = 0; i < 20; ++i) {
    PhFloorPlacement place;
    place.x = any(random);
    place.height = 1.0f + any(random);
    place.z = any(random);
    place.yaw = 180.0f * any(random);
    place.tilt = 90.0f * any(random);
    place.roll = 45.0f * any(random);
    const PhMatrix4f m = phFloorFromDevice(place);
    const Axes axes = axesOf(place);
    const PhVector3f optical(any(random), any(random), 2.0f + any(random));
    const PhVector3f expected = onFloor(axes, optical);
    for (int r = 0; r < 3; ++r) {
      const float got = m(r, 0) * optical.x() + m(r, 1) * optical.y() +
                        m(r, 2) * optical.z() + m(r, 3);
      EXPECT_NEAR(got, axis(expected, r), 1e-4f) << "row " << r << " try " << i;
    }
  }
}

TEST(PhFloorPlacing, LookingStraightAheadAndLevel) {
  // Written out: a level camera a metre up sees the floor below it as down.
  PhFloorPlacement place;
  const PhMatrix4f m = phFloorFromDevice(place);
  // Optical (0, 1, 2): one metre down, two ahead.
  EXPECT_NEAR(m(1, 1) * 1.0f + m(1, 2) * 2.0f + m(1, 3), 0.0f, 1e-6f);
  EXPECT_NEAR(m(2, 1) * 1.0f + m(2, 2) * 2.0f + m(2, 3), 2.0f, 1e-6f);
}

TEST(PhFloorFinding, TheFloorSaysHowHighAndHowTurned) {
  World world;
  world.boxes = {boxAt(0.9f, 1.2f, 0.25f, 0.3f), boxAt(1.3f, 1.4f, 0.2f, 0.5f)};
  for (const float tilt : {42.0f, 15.0f, 70.0f}) {
    Camera camera = aCamera();
    camera.place.tilt = tilt;
    std::mt19937 random(11);
    const auto points = opticalPointsOf(world, camera, 0.003f, &random);
    ASSERT_GT(points.size(), 1000u);
    PhFloorPlacement guess;
    guess.x = camera.place.x;
    guess.z = camera.place.z;
    guess.yaw = camera.place.yaw;
    const PhFloorFit fit = phFindFloor(points, guess);
    ASSERT_TRUE(fit.found);
    EXPECT_NEAR(fit.placement.height, camera.place.height, 0.01f) << tilt;
    EXPECT_NEAR(fit.placement.tilt, camera.place.tilt, 0.5f) << tilt;
    EXPECT_NEAR(fit.placement.roll, camera.place.roll, 0.5f) << tilt;
    // What it was not asked about, it leaves alone.
    EXPECT_EQ(fit.placement.x, guess.x);
    EXPECT_EQ(fit.placement.z, guess.z);
    EXPECT_EQ(fit.placement.yaw, guess.yaw);
  }
}

TEST(PhFloorFinding, LookingStraightDownTheFloorIsStillUnderIt) {
  // Straight down, roll and yaw are the same turn: whatever it says, the
  // floor it saw has to come out at y = 0.
  World world;
  world.boxes = {boxAt(0.2f, 0.1f, 0.3f, 0.4f)};
  Camera camera;
  camera.place.height = 2.5f;
  camera.place.tilt = 90.0f;
  const auto points = opticalPointsOf(world, camera);
  const PhFloorFit fit = phFindFloor(points, PhFloorPlacement{});
  ASSERT_TRUE(fit.found);
  EXPECT_NEAR(fit.placement.height, 2.5f, 0.01f);
  EXPECT_NEAR(fit.placement.tilt, 90.0f, 0.5f);
  const PhMatrix4f m = phFloorFromDevice(fit.placement);
  int onFloor = 0;
  for (const PhVector3f &p : points) {
    const float y =
        m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 2) * p.z() + m(1, 3);
    EXPECT_GT(y, -0.01f);
    onFloor += std::abs(y) < 0.01f;
  }
  EXPECT_GT(onFloor, static_cast<int>(points.size()) / 2);
}

TEST(PhFloorFinding, NothingFlatIsNoFloor) {
  EXPECT_FALSE(phFindFloor({}, PhFloorPlacement{}).found);
  const std::vector<PhVector3f> two = {PhVector3f(0, 0, 1),
                                       PhVector3f(1, 0, 1)};
  EXPECT_FALSE(phFindFloor(two, PhFloorPlacement{}).found);
}

TEST(PhCellGrouping, ThingsApartAreTwoWithTheirTops) {
  PhFloorGrid grid(0.02f);
  for (float x = 0.0f; x <= 0.2f; x += 0.005f)
    for (float z = 0.0f; z <= 0.1f; z += 0.005f)
      grid.add(PhVector3f(x, 0.3f + 0.1f * x, z));
  for (float x = 1.0f; x <= 1.1f; x += 0.005f)
    for (float z = -0.5f; z <= -0.4f; z += 0.005f)
      grid.add(PhVector3f(x, 0.7f, z));
  std::unordered_map<int64_t, int> groupOfCell;
  auto groups = phGroupCells(grid, 0.05f, 3, &groupOfCell);
  ASSERT_EQ(groups.size(), 2u);
  std::ranges::sort(groups, {},
                    [](const PhPointGroup &g) { return g.centre.x(); });
  EXPECT_NEAR(groups[0].centre.x(), 0.1f, 0.01f);
  EXPECT_NEAR(groups[0].centre.y(), 0.05f, 0.01f);
  EXPECT_NEAR(groups[0].min.x(), 0.0f, 1e-4f);
  EXPECT_NEAR(groups[0].max.x(), 0.2f, 0.006f);
  EXPECT_NEAR(groups[0].height, 0.32f, 0.001f);
  EXPECT_NEAR(groups[1].centre.y(), -0.45f, 0.01f);
  EXPECT_NEAR(groups[1].height, 0.7f, 1e-5f);
  // Every cell is in one or the other.
  EXPECT_EQ(groupOfCell.size(), grid.cells().size());
  for (const auto &[key, group] : groupOfCell)
    EXPECT_TRUE(group == 0 || group == 1);
}

TEST(PhCellGrouping, AGapNarrowerThanTheDistanceIsBridged) {
  PhFloorGrid grid(0.02f);
  for (float x : {0.0f, 0.01f, 0.07f, 0.08f})
    for (int i = 0; i < 4; ++i)
      grid.add(PhVector3f(x, 0.1f, 0.0f));
  EXPECT_EQ(phGroupCells(grid, 0.08f, 3).size(), 1u);
  EXPECT_EQ(phGroupCells(grid, 0.03f, 3).size(), 2u);
}

TEST(PhCellGrouping, ACellWithTooFewPointsIsNothing) {
  PhFloorGrid grid(0.03f);
  grid.add(PhVector3f(0.0f, 0.2f, 0.0f));
  grid.add(PhVector3f(0.01f, 0.2f, 0.0f));
  std::unordered_map<int64_t, int> groupOfCell;
  EXPECT_TRUE(phGroupCells(grid, 0.1f, 3, &groupOfCell).empty());
  EXPECT_TRUE(groupOfCell.empty());
  EXPECT_EQ(phGroupCells(grid, 0.1f, 2).size(), 1u);
}

TEST(PhFloorBackgroundTest, WhatIsAlwaysThereIsLeftOutAndKept) {
  World empty;
  const Box table{PhVector3f(0.6f, 0.0f, 0.9f), PhVector3f(1.4f, 0.7f, 1.6f)};
  empty.boxes = {table};
  const Camera camera = aCamera();
  const PhMatrix4f m = phFloorFromDevice(camera.place);
  const auto toFloor = [&](const PhVector3f &p) {
    return PhVector3f(
        m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 2) * p.z() + m(0, 3),
        m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 2) * p.z() + m(1, 3),
        m(2, 0) * p.x() + m(2, 1) * p.y() + m(2, 2) * p.z() + m(2, 3));
  };
  std::mt19937 random(5);
  std::vector<PhFloorGrid> grids;
  for (int i = 0; i < 10; ++i) {
    PhFloorGrid grid(0.03f);
    for (const PhVector3f &p :
         opticalPointsOf(empty, camera, 0.003f, &random)) {
      const PhVector3f f = toFloor(p);
      if (f.y() > 0.03f)
        grid.add(f);
    }
    grids.push_back(std::move(grid));
  }
  PhFloorBackground background;
  background.learn(grids);
  ASSERT_FALSE(background.empty());

  // A cup on the table: only the cup is left.
  World withCup = empty;
  withCup.boxes.push_back(
      {PhVector3f(0.95f, 0.7f, 1.2f), PhVector3f(1.05f, 0.82f, 1.3f)});
  PhFloorGrid grid(0.03f);
  int left = 0, gone = 0;
  for (const PhVector3f &p :
       opticalPointsOf(withCup, camera, 0.003f, &random)) {
    const PhVector3f f = toFloor(p);
    if (f.y() <= 0.03f)
      continue;
    if (background.covers(f, 0.03f)) {
      ++gone;
      continue;
    }
    ++left;
    grid.add(f);
  }
  EXPECT_GT(gone, 500);
  const auto groups = phGroupCells(grid, 0.06f, 3);
  ASSERT_EQ(groups.size(), 1u) << left << " points left";
  EXPECT_NEAR(groups[0].centre.x(), 1.0f, 0.05f);
  EXPECT_NEAR(groups[0].centre.y(), 1.25f, 0.06f);
  EXPECT_NEAR(groups[0].height, 0.82f, 0.01f);

  PhFloorBackground loaded;
  loaded.load(background.save());
  EXPECT_EQ(loaded.save(), background.save());
  EXPECT_FLOAT_EQ(loaded.cellSize(), 0.03f);
  loaded.load({});
  EXPECT_TRUE(loaded.empty());
}

TEST(PhViewMarginsTest, HowFarInsideTheViewAPointIs) {
  const PhCameraIntrinsics lens =
      PhCameraIntrinsics::fromFovY(160, 120, 2.0f * std::atan(0.5f));
  // The view's top edge rises cy / fy for each metre out, its sides cx / fx
  // and (width - cx) / fx.
  const float up = lens.cy / lens.fy;
  const float left = lens.cx / lens.fx;
  const float right = (160.0f - lens.cx) / lens.fx;
  EXPECT_NEAR(up, 0.5f, 0.01f);
  const PhViewMargins middle =
      phViewMargins(lens, PhVector3f(0.0f, 0.0f, 2.0f));
  EXPECT_NEAR(middle.top, 2.0f * up, 1e-4f);
  EXPECT_NEAR(middle.side, 2.0f * std::min(left, right), 1e-4f);
  // On the top edge, and past it; to the right, near the side; behind.
  EXPECT_NEAR(phViewMargins(lens, PhVector3f(0.0f, 2.0f * up, 2.0f)).top, 0.0f,
              1e-4f);
  EXPECT_LT(phViewMargins(lens, PhVector3f(0.0f, 1.2f, 2.0f)).top, 0.0f);
  EXPECT_NEAR(phViewMargins(lens, PhVector3f(1.3f, 0.0f, 2.0f)).side,
              2.0f * right - 1.3f, 1e-4f);
  EXPECT_NEAR(phViewMargins(lens, PhVector3f(-1.3f, 0.0f, 2.0f)).side,
              2.0f * left - 1.3f, 1e-4f);
  EXPECT_LT(phViewMargins(lens, PhVector3f(0.0f, 0.0f, -1.0f)).top, 0.0f);
}

namespace {

// A small robot's depth camera: a quarter of a 424 x 240 picture each way,
// 25 cm over the floor and looking 15 degrees down, at (0, 0) along +z. What
// it sees from 10 cm to 1.2 m over the floor, grouped as the Follow Target
// component groups it; and which groups look like legs.
struct LegsSeen {
  std::vector<PhPointGroup> groups;
  std::vector<PhLegsLook> looks;
};

LegsSeen legsSeenIn(const World &world) {
  Camera camera;
  camera.lens = PhCameraIntrinsics::fromFovY(106, 60, 42.0f * kPi / 180.0f);
  camera.place.height = 0.245f;
  camera.place.tilt = 15.0f;
  const Axes axes = axesOf(camera.place);
  std::vector<PhVector3f> points;
  std::vector<PhViewMargins> margins;
  PhFloorGrid cells(0.05f);
  for (const PhVector3f &optical : opticalPointsOf(world, camera)) {
    const PhVector3f p = onFloor(axes, optical);
    if (p.y() < 0.1f || p.y() > 1.2f)
      continue;
    points.push_back(p);
    margins.push_back(phViewMargins(
        camera.lens, PhVector3f(optical.x(), -optical.y(), optical.z())));
    cells.add(p);
  }
  LegsSeen seen;
  for (const PhPointGroup &group : phGroupCells(cells, 0.12f, 2))
    if (group.points >= 8)
      seen.groups.push_back(group);
  seen.looks = phLooksLikeLegs(points, margins, seen.groups);
  return seen;
}

// How the group nearest (x, z) looks.
PhLegsLook lookAt(const LegsSeen &seen, float x, float z) {
  int best = -1;
  float bestDistance = 0.3f;
  for (size_t i = 0; i < seen.groups.size(); ++i) {
    const PhVector2f &c = seen.groups[i].centre;
    if (const float d = std::hypot(c.x() - x, c.y() - z); d < bestDistance) {
      bestDistance = d;
      best = static_cast<int>(i);
    }
  }
  EXPECT_GE(best, 0) << "nothing seen at " << x << ", " << z;
  return best >= 0 ? seen.looks[best] : PhLegsLook::Not;
}

bool legsAt(const LegsSeen &seen, float x, float z) {
  return lookAt(seen, x, z) == PhLegsLook::Legs;
}

Box legAt(float x, float z) { return boxAt(x, z, 0.12f, 0.85f); }

} // namespace

TEST(PhLegsTest, APersonsLegsAreAPersonAndABoxIsNot) {
  World world;
  // Someone 1.3 m ahead; a crate, a low narrow box and a pole beside them.
  world.boxes = {
      legAt(-0.09f, 1.3f), legAt(0.09f, 1.3f), boxAt(0.5f, 1.7f, 0.45f, 0.6f),
      boxAt(0.35f, 0.9f, 0.15f, 0.2f), boxAt(-0.6f, 1.2f, 0.05f, 1.0f)};
  const LegsSeen seen = legsSeenIn(world);
  EXPECT_EQ(lookAt(seen, 0.0f, 1.3f), PhLegsLook::Legs);
  EXPECT_EQ(lookAt(seen, 0.5f, 1.65f), PhLegsLook::Not);
  EXPECT_EQ(lookAt(seen, 0.35f, 0.9f), PhLegsLook::Not);
  // A pole looks the same.
  EXPECT_EQ(lookAt(seen, -0.6f, 1.2f), PhLegsLook::Legs);
}

TEST(PhLegsTest, ALegOrTwoAtAnyDistanceTheyCanBeFollowedFrom) {
  // From the keepDistance (1 m) out: nearer than about 0.8 m the view's top
  // is under lowestTop (0.32 m).
  for (float z : {1.0f, 1.5f, 2.0f, 2.5f}) {
    World one, apart;
    one.boxes = {legAt(0.0f, z)};
    // Striding: one ahead of the other.
    apart.boxes = {legAt(-0.08f, z - 0.12f), legAt(0.08f, z + 0.12f)};
    EXPECT_TRUE(legsAt(legsSeenIn(one), 0.0f, z)) << z;
    EXPECT_TRUE(legsAt(legsSeenIn(apart), 0.0f, z)) << z;
  }
}

TEST(PhLegsTest, WalkingAcrossTheViewOneLegHidesTheOther) {
  // To the right, 25 degrees off, walking right: one leg behind the other,
  // swinging. Never not a person, and a person in most steps.
  int legs = 0, steps = 0;
  for (float swing = -0.12f; swing <= 0.121f; swing += 0.03f) {
    World world;
    world.boxes = {legAt(0.6f + swing, 1.21f), legAt(0.6f - swing, 1.39f)};
    const LegsSeen seen = legsSeenIn(world);
    // (A sliver of the hidden leg, its top hidden too, may be apart.)
    EXPECT_NE(lookAt(seen, 0.6f, 1.3f), PhLegsLook::Not) << swing;
    legs += legsAt(seen, 0.6f, 1.3f) ? 1 : 0;
    ++steps;
  }
  EXPECT_GE(legs, steps - 2);
}

TEST(PhLegsTest, ABoxSeenBetweenSomeonesLegsIsNotALeg) {
  // A 0.4 m crate 1.9 m out, the view's top 0.45 m over the floor there,
  // seen in slices between the legs of someone 1.3 m out.
  World world;
  world.boxes = {legAt(-0.09f, 1.3f), legAt(0.09f, 1.3f),
                 boxAt(0.0f, 2.1f, 0.4f, 0.4f)};
  const LegsSeen seen = legsSeenIn(world);
  EXPECT_EQ(lookAt(seen, 0.0f, 1.3f), PhLegsLook::Legs);
  EXPECT_NE(lookAt(seen, 0.0f, 1.95f), PhLegsLook::Legs);
}

TEST(PhLegsTest, CloseByEveryBoxGoesUpOutOfTheView) {
  // 0.55 m out the view's top is 0.3 m over the floor: a 0.3 m box goes on
  // up out of it, as a leg would. Seen from 1.3 m, it does not.
  World close, far;
  close.boxes = {boxAt(0.0f, 0.65f, 0.2f, 0.3f)};
  far.boxes = {boxAt(0.0f, 1.4f, 0.2f, 0.3f)};
  EXPECT_EQ(lookAt(legsSeenIn(close), 0.0f, 0.6f), PhLegsLook::Maybe);
  EXPECT_EQ(lookAt(legsSeenIn(far), 0.0f, 1.35f), PhLegsLook::Not);
  // Legs that close are no different.
  World legs;
  legs.boxes = {legAt(0.0f, 0.6f)};
  EXPECT_EQ(lookAt(legsSeenIn(legs), 0.0f, 0.6f), PhLegsLook::Maybe);
}

TEST(PhLegsTest, WhatTheViewsSideCutsOffMayBeAnything) {
  // The view's top reaches 0.64 m to the side at 1 m out; a leg's top 1.5 m
  // out is cut off from 0.95 m.
  World inside, cut, wide;
  inside.boxes = {legAt(0.7f, 1.5f)};
  cut.boxes = {legAt(1.02f, 1.5f)};
  wide.boxes = {boxAt(0.95f, 1.5f, 0.4f, 1.0f)};
  EXPECT_EQ(lookAt(legsSeenIn(inside), 0.7f, 1.5f), PhLegsLook::Legs);
  EXPECT_EQ(lookAt(legsSeenIn(cut), 0.98f, 1.5f), PhLegsLook::Maybe);
  EXPECT_EQ(lookAt(legsSeenIn(wide), 0.9f, 1.45f), PhLegsLook::Maybe);
}

TEST(PhLegsTest, AWideThingThatGoesUpOutOfTheViewIsNotAPerson) {
  World world;
  world.boxes = {boxAt(0.0f, 1.3f, 0.4f, 1.0f)};
  EXPECT_EQ(lookAt(legsSeenIn(world), 0.0f, 1.3f), PhLegsLook::Not);
  // Nor a wall.
  World wall;
  wall.boxes = {{PhVector3f(-1.5f, 0.0f, 2.0f), PhVector3f(1.5f, 1.0f, 2.1f)}};
  EXPECT_EQ(lookAt(legsSeenIn(wall), 0.0f, 2.0f), PhLegsLook::Not);
}

TEST(PhLegsTest, TwoLegsAStrideApartAreOnePerson) {
  const auto group = [](float x, float z, int points) {
    PhPointGroup g;
    g.centre = PhVector2f(x, z);
    g.min = PhVector2f(x - 0.06f, z - 0.06f);
    g.max = PhVector2f(x + 0.06f, z + 0.06f);
    g.points = points;
    g.height = 0.4f;
    return g;
  };
  // Two legs 0.3 m apart, a leg cut off by the view's side beside a third,
  // and a box beside a fourth.
  std::vector<PhPointGroup> groups = {
      group(0.0f, 1.0f, 100), group(0.2f, 1.22f, 300), group(1.5f, 1.0f, 50),
      group(1.5f, 1.3f, 50),  group(-1.5f, 1.0f, 50),  group(-1.5f, 1.3f, 50)};
  std::vector<PhLegsLook> looks = {PhLegsLook::Legs, PhLegsLook::Legs,
                                   PhLegsLook::Legs, PhLegsLook::Maybe,
                                   PhLegsLook::Legs, PhLegsLook::Not};
  phPairLegs(groups, looks);
  ASSERT_EQ(groups.size(), 4u);
  EXPECT_EQ(std::ranges::count(looks, PhLegsLook::Legs), 3);
  EXPECT_EQ(std::ranges::count(looks, PhLegsLook::Not), 1);
  const auto pairAt = std::ranges::find_if(
      groups, [](const PhPointGroup &g) { return g.points == 400; });
  ASSERT_NE(pairAt, groups.end());
  EXPECT_NEAR(pairAt->centre.x(), 0.15f, 1e-5f);
  EXPECT_NEAR(pairAt->min.x(), -0.06f, 1e-5f);
  EXPECT_NEAR(pairAt->max.y(), 1.28f, 1e-5f);
  // Further apart than a stride, they stay two.
  std::vector<PhPointGroup> apart = {group(0.0f, 1.0f, 100),
                                     group(0.0f, 1.6f, 100)};
  std::vector<PhLegsLook> both = {PhLegsLook::Legs, PhLegsLook::Legs};
  phPairLegs(apart, both);
  EXPECT_EQ(apart.size(), 2u);
}

TEST(PhTrackerGroups, SaysWhichGroupItTook) {
  PhObjectTracker tracker;
  tracker.options.appearTime = 0.0f;
  PhPointGroup a, b;
  a.centre = PhVector2f(0.0f, 0.0f);
  a.height = 0.4f;
  b.centre = PhVector2f(2.0f, 0.0f);
  const std::vector<PhPointGroup> first = {a, b};
  tracker.update(first, 0.0f);
  ASSERT_EQ(tracker.groupIds().size(), 2u);
  const int idA = tracker.groupIds()[0];
  const int idB = tracker.groupIds()[1];
  EXPECT_NE(idA, 0);
  EXPECT_NE(idA, idB);
  // Given the other way round, each keeps its own.
  const std::vector<PhPointGroup> swapped = {b, a};
  const auto &objects = tracker.update(swapped, 0.05f);
  EXPECT_EQ(tracker.groupIds()[0], idB);
  EXPECT_EQ(tracker.groupIds()[1], idA);
  ASSERT_EQ(objects.size(), 2u);
  EXPECT_NEAR(nearestTo(objects, 0.0f, 0.0f)->height, 0.4f, 1e-6f);
  EXPECT_EQ(nearestTo(objects, 2.0f, 0.0f)->height, 0.0f);
}

namespace {

class FakeDepthCamera final : public PhSensorSourceResource {
public:
  FakeDepthCamera() { setSensors({depth}); }
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");
};

// A scanner whose points come in its own frame (x forward, y left, z up), with
// the turn into the device's optical frame in its pose.
class FakeLidar final : public PhSensorSourceResource {
public:
  FakeLidar() {
    PhMatrix4f toOptical = PhMatrix4f::Identity();
    toOptical(0, 0) = 0.0f;
    toOptical(1, 1) = 0.0f;
    toOptical(2, 2) = 0.0f;
    toOptical(0, 1) = -1.0f; // right = -left
    toOptical(1, 2) = -1.0f; // down = -up
    toOptical(2, 0) = 1.0f;  // forward
    toOptical(3, 3) = 1.0f;
    points->setToDevice(toOptical);
    setSensors({points});
  }
  std::shared_ptr<PhPointCloudSensor> points =
      std::make_shared<PhPointCloudSensor>("Points");
};

// Something sending what it sees of a world for as long as it lives.
class Sending {
public:
  explicit Sending(std::function<void()> send) {
    _thread = std::jthread([send = std::move(send)](std::stop_token stop) {
      while (!stop.stop_requested()) {
        send();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
      }
    });
  }

private:
  std::jthread _thread;
};

bool waitFor(const std::function<bool()> &condition, double seconds = 8.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

std::vector<PhTrackedObject> objectsOf(PhPointCloudTrackerResource &tracker) {
  const auto frame = tracker.find<PhObjectSensor>("Objects")->latest();
  return frame ? frame->objects : std::vector<PhTrackedObject>{};
}

void placeAt(PhPointCloudTrackerResource &tracker, const PhFloorPlacement &p) {
  tracker.setPositions({PhVector3f(p.x, p.height, p.z)});
  tracker.setRotations({PhVector3f(p.yaw, p.tilt, p.roll)});
}

} // namespace

TEST(PhPointCloudTrackerAsset, FollowsWhatStandsOnTheFloor) {
  auto device = std::make_shared<FakeDepthCamera>();
  World world;
  world.boxes = {boxAt(0.9f, 1.2f, 0.25f, 0.3f), boxAt(1.4f, 1.5f, 0.2f, 0.5f)};
  const Camera camera = aCamera();
  Sending sending([&] { device->depth->publish(depthFrameOf(world, camera)); });

  PhPointCloudTrackerResource tracker;
  tracker.setSources({device});
  tracker.setStride(1);
  placeAt(tracker, camera.place);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectsOf(tracker).size() == 2; }))
      << tracker.getStatus().message;
  EXPECT_TRUE(tracker.isStreaming());
  const auto objects = objectsOf(tracker);
  const PhTrackedObject *low = nearestTo(objects, 0.9f, 1.2f);
  const PhTrackedObject *tall = nearestTo(objects, 1.4f, 1.5f);
  ASSERT_NE(low, tall);
  // The middle of what is seen of it: its top and the side facing the camera.
  EXPECT_NEAR(low->position.x(), 0.9f, 0.06f);
  EXPECT_NEAR(low->position.z(), 1.2f, 0.06f);
  EXPECT_NEAR(low->height, 0.3f, 0.02f);
  EXPECT_NEAR(low->width, 0.25f, 0.05f);
  EXPECT_NEAR(tall->position.x(), 1.4f, 0.06f);
  EXPECT_NEAR(tall->position.z(), 1.5f, 0.06f);
  EXPECT_NEAR(tall->height, 0.5f, 0.02f);

  // What stood over the floor, in the colours of what it was taken for.
  const auto shown = tracker.find<PhPointCloudSensor>("Points")->latest();
  ASSERT_TRUE(shown);
  ASSERT_GT(shown->points->getPointCount(), 100u);
  // Most of it in two colours, one for each box; the rest, at their edges, in
  // cells with too few points to be anything.
  int coloured = 0;
  std::set<std::tuple<float, float, float>> colours;
  PhVector3f p;
  for (uint32_t i = 0; i < shown->points->getPointCount(); ++i) {
    ASSERT_TRUE(shown->points->readPosition(i, p));
    EXPECT_GT(p.y(), 0.02f);
    PhColor colour;
    shown->points->readColor(i, colour);
    if (colour.r == colour.g && colour.g == colour.b)
      continue;
    ++coloured;
    colours.emplace(colour.r, colour.g, colour.b);
  }
  EXPECT_GT(coloured, static_cast<int>(shown->points->getPointCount()) * 3 / 4);
  EXPECT_EQ(colours.size(), 2u);

  ASSERT_TRUE(waitFor([&] {
    return tracker.find<PhCameraSensor>("Map")->latest() != nullptr;
  }));
  const auto picture = tracker.find<PhCameraSensor>("Map")->latest()->image;
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), picture->height());
  EXPECT_TRUE(waitFor([&] {
    return tracker.getStatus().message.find("1 of 1 sensors, 2 objects") !=
           std::string::npos;
  })) << tracker.getStatus().message;
  tracker.disable();
  EXPECT_FALSE(tracker.isStreaming());
}

TEST(PhPointCloudTrackerAsset, FindFloorPlacesTheCamera) {
  auto device = std::make_shared<FakeDepthCamera>();
  World world;
  world.boxes = {boxAt(1.0f, 1.3f, 0.3f, 0.4f)};
  const Camera camera = aCamera();
  Sending sending([&] { device->depth->publish(depthFrameOf(world, camera)); });

  PhPointCloudTrackerResource tracker;
  tracker.setSources({device});
  // The camera here has few pixels: every one of them, so that the far side of
  // the box's top has enough in each cell.
  tracker.setStride(1);
  // Where it is across the floor and which way it faces, but not how high or
  // how tilted.
  PhFloorPlacement told = camera.place;
  told.height = 1.0f;
  told.tilt = 0.0f;
  told.roll = 0.0f;
  placeAt(tracker, told);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return tracker.isStreaming(); }));
  tracker.findFloor();
  ASSERT_TRUE(waitFor([&] {
    const auto rotations = tracker.getRotations();
    return !rotations.empty() && rotations[0].y() > 30.0f;
  })) << tracker.getStatus().message;
  EXPECT_NE(tracker.getStatus().message.find("over the floor"),
            std::string::npos)
      << tracker.getStatus().message;
  EXPECT_NEAR(tracker.getPositions()[0].y(), camera.place.height, 0.01f);
  EXPECT_FLOAT_EQ(tracker.getPositions()[0].x(), camera.place.x);
  EXPECT_NEAR(tracker.getRotations()[0].y(), camera.place.tilt, 0.5f);
  EXPECT_NEAR(tracker.getRotations()[0].z(), camera.place.roll, 0.5f);
  EXPECT_FLOAT_EQ(tracker.getRotations()[0].x(), camera.place.yaw);

  // Not the last of what it made of the view before (which is all the room,
  // tipped up): the box on the floor.
  ASSERT_TRUE(waitFor([&] {
    const auto objects = objectsOf(tracker);
    return objects.size() == 1 && objects[0].height < 1.0f;
  })) << tracker.getStatus().message;
  const auto objects = objectsOf(tracker);
  EXPECT_NEAR(objects[0].position.x(), 1.0f, 0.06f);
  EXPECT_NEAR(objects[0].position.z(), 1.3f, 0.06f);
  EXPECT_NEAR(objects[0].height, 0.4f, 0.02f);
  tracker.disable();
}

TEST(PhPointCloudTrackerAsset, TheBackgroundIsLearnedThenLeftOut) {
  auto device = std::make_shared<FakeDepthCamera>();
  std::mutex mutex;
  World world;
  world.boxes = {{PhVector3f(0.6f, 0.0f, 0.9f), PhVector3f(1.4f, 0.7f, 1.6f)}};
  const Camera camera = aCamera();
  Sending sending([&] {
    World now;
    {
      std::lock_guard lock(mutex);
      now = world;
    }
    device->depth->publish(depthFrameOf(now, camera));
  });

  PhPointCloudTrackerResource tracker;
  tracker.setSources({device});
  placeAt(tracker, camera.place);
  tracker.enable();
  // The table is a thing until it knows better.
  ASSERT_TRUE(waitFor([&] { return objectsOf(tracker).size() == 1; }))
      << tracker.getStatus().message;
  tracker.learnBackground();
  EXPECT_TRUE(tracker.isLearning());
  ASSERT_TRUE(waitFor([&] { return !tracker.isLearning(); }));
  EXPECT_FALSE(tracker.getBackground().empty());
  ASSERT_TRUE(waitFor([&] { return objectsOf(tracker).empty(); }))
      << tracker.getStatus().message;

  {
    std::lock_guard lock(mutex);
    world.boxes.push_back(
        {PhVector3f(0.95f, 0.7f, 1.2f), PhVector3f(1.05f, 0.82f, 1.3f)});
  }
  ASSERT_TRUE(waitFor([&] { return objectsOf(tracker).size() == 1; }))
      << tracker.getStatus().message;
  const auto cup = objectsOf(tracker)[0];
  EXPECT_NEAR(cup.position.x(), 1.0f, 0.05f);
  EXPECT_NEAR(cup.position.z(), 1.25f, 0.06f);
  EXPECT_NEAR(cup.height, 0.82f, 0.02f);

  tracker.clearBackground();
  EXPECT_TRUE(tracker.getBackground().empty());
  tracker.disable();
}

TEST(PhPointCloudTrackerAsset, AScannersPointsComeThroughItsPose) {
  auto device = std::make_shared<FakeLidar>();
  World world;
  world.boxes = {boxAt(0.9f, 1.2f, 0.25f, 0.3f)};
  const Camera camera = aCamera();
  const auto optical = opticalPointsOf(world, camera);
  // In the scanner's own frame: forward = optical z, left = -x, up = -y.
  std::vector<PhPointCloud::Point> own;
  for (const PhVector3f &p : optical) {
    PhPointCloud::Point point;
    point.position = PhVector3f(p.z(), -p.x(), -p.y());
    own.push_back(point);
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(own);
  Sending sending([&] {
    PhPointCloudFrame frame;
    frame.points = cloud;
    device->points->publish(std::move(frame));
  });

  PhPointCloudTrackerResource tracker;
  tracker.setSources({device});
  placeAt(tracker, camera.place);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectsOf(tracker).size() == 1; }))
      << tracker.getStatus().message;
  const auto object = objectsOf(tracker)[0];
  EXPECT_NEAR(object.position.x(), 0.9f, 0.06f);
  EXPECT_NEAR(object.position.z(), 1.2f, 0.06f);
  EXPECT_NEAR(object.height, 0.3f, 0.02f);
  EXPECT_EQ(tracker.getSensorListStr(), "Points");
  tracker.disable();
}

TEST(PhPointCloudTrackerAsset, OutsideTheAreaOrTheHeightsIsNothing) {
  auto device = std::make_shared<FakeDepthCamera>();
  World world;
  world.boxes = {boxAt(0.9f, 1.2f, 0.25f, 0.3f), boxAt(1.4f, 1.5f, 0.2f, 0.5f)};
  const Camera camera = aCamera();
  Sending sending([&] { device->depth->publish(depthFrameOf(world, camera)); });

  PhPointCloudTrackerResource tracker;
  tracker.setSources({device});
  placeAt(tracker, camera.place);
  tracker.setAreaMin(PhVector2f(1.2f, 1.3f));
  tracker.setAreaMax(PhVector2f(1.7f, 1.8f));
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectsOf(tracker).size() == 1; }))
      << tracker.getStatus().message;
  EXPECT_NEAR(objectsOf(tracker)[0].position.x(), 1.4f, 0.06f);

  // Only what is higher than the low box.
  tracker.setAreaMax(tracker.getAreaMin());
  tracker.setLowest(0.35f);
  ASSERT_TRUE(waitFor([&] {
    const auto objects = objectsOf(tracker);
    return objects.size() == 1 &&
           std::abs(objects[0].position.x() - 1.4f) < 0.08f;
  })) << tracker.getStatus().message;
  tracker.disable();
}

TEST(PhPointCloudTrackerAsset, ItsSettingsSurviveAnAsset) {
  PhPointCloudTrackerResource tracker;
  tracker.setSensor("Depth");
  tracker.setStride(3);
  tracker.setPositions({PhVector3f(1.0f, 2.0f, 3.0f)});
  tracker.setRotations({PhVector3f(10.0f, 40.0f, -2.0f)});
  tracker.setLowest(0.05f);
  tracker.setHighest(1.8f);
  tracker.setAreaMin(PhVector2f(-1.0f, -2.0f));
  tracker.setAreaMax(PhVector2f(3.0f, 4.0f));
  tracker.setCellSize(0.04f);
  tracker.setFewestPoints(7);
  tracker.setGroupDistance(0.12f);
  tracker.setSmallestObject(0.06f);
  tracker.setLargestObject(1.5f);
  tracker.setTrackDistance(0.4f);
  tracker.setLostTime(1.2f);
  tracker.setBackgroundMargin(0.05f);
  tracker.setBackground({0.03f, 1.0f, 2.0f, 0.75f});

  PhPointCloudTrackerResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(&tracker, tracker.getTypeInfo())));
  EXPECT_EQ(loaded.getSensor(), "Depth");
  EXPECT_EQ(loaded.getStride(), 3);
  ASSERT_EQ(loaded.getPositions().size(), 1u);
  EXPECT_FLOAT_EQ(loaded.getPositions()[0].y(), 2.0f);
  ASSERT_EQ(loaded.getRotations().size(), 1u);
  EXPECT_FLOAT_EQ(loaded.getRotations()[0].y(), 40.0f);
  EXPECT_FLOAT_EQ(loaded.getLowest(), 0.05f);
  EXPECT_FLOAT_EQ(loaded.getHighest(), 1.8f);
  EXPECT_FLOAT_EQ(loaded.getAreaMax().y(), 4.0f);
  EXPECT_FLOAT_EQ(loaded.getCellSize(), 0.04f);
  EXPECT_EQ(loaded.getFewestPoints(), 7);
  EXPECT_FLOAT_EQ(loaded.getGroupDistance(), 0.12f);
  EXPECT_FLOAT_EQ(loaded.getSmallestObject(), 0.06f);
  EXPECT_FLOAT_EQ(loaded.getLargestObject(), 1.5f);
  EXPECT_FLOAT_EQ(loaded.getTrackDistance(), 0.4f);
  EXPECT_FLOAT_EQ(loaded.getLostTime(), 1.2f);
  EXPECT_FLOAT_EQ(loaded.getBackgroundMargin(), 0.05f);
  EXPECT_EQ(loaded.getBackground(), tracker.getBackground());
}

TEST(PhPointCloudTrackerAsset, ZonesLeaveOutAndSayWhereThingsAre) {
  auto device = std::make_shared<FakeDepthCamera>();
  World world;
  world.boxes = {boxAt(0.9f, 1.2f, 0.25f, 0.3f), boxAt(1.4f, 1.5f, 0.2f, 0.5f)};
  const Camera camera = aCamera();
  Sending sending([&] { device->depth->publish(depthFrameOf(world, camera)); });

  // The low box stands where something is always moving: left out.
  auto fan = std::make_shared<PhTrackingZoneResource>();
  fan->setUse(PhZoneUse::Exclude);
  fan->setPosition(PhVector3f(0.9f, 0.0f, 1.2f));
  fan->setSize(PhVector3f(0.5f, 1.0f, 0.5f));
  // A ring round where the tall one stands, for whoever comes close.
  auto ring = std::make_shared<PhTrackingZoneResource>();
  ring->setNumber(2);
  ring->setShape(PhZoneShape::Cylinder);
  ring->setPosition(PhVector3f(1.4f, 0.0f, 1.2f));
  ring->setRadius(0.6f);
  ring->setHeight(1.0f);
  ring->setDwellTime(0.2f);

  PhPointCloudTrackerResource tracker;
  tracker.setSources({device});
  placeAt(tracker, camera.place);
  tracker.setZones({fan, ring});
  tracker.setMapView(PhTrackingMapView::Around);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] {
    const auto objects = objectsOf(tracker);
    return objects.size() == 1 && objects[0].dwelling;
  })) << tracker.getStatus().message;
  const PhTrackedObject object = objectsOf(tracker)[0];
  EXPECT_NEAR(object.position.x(), 1.4f, 0.06f);
  EXPECT_EQ(object.zone, 2);
  // It stands 0.3 m along the ring's +z from its middle: 0 degrees round, a
  // half of the way out.
  EXPECT_NEAR(object.spot.y(), 0.5f, 0.12f);
  EXPECT_TRUE(object.spot.x() < 0.05f || object.spot.x() > 0.95f)
      << object.spot.x();
  // The ring laid flat comes out as the Map.
  auto map = tracker.find<PhCameraSensor>("Map");
  ASSERT_TRUE(map);
  EXPECT_TRUE(waitFor([&] { return map->frameCount() > 0; }));
  tracker.disable();
}
