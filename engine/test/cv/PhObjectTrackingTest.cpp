#include "cv/PhObjectTracking.hpp"

#include "PhEngine.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhTensor.hpp"
#include "math/PhOneEuroFilter.hpp"
#include "network/PhOsc.hpp"
#include "network/PhUdpSocket.hpp"
#include "resource/cv/PhDummyObjectsResource.hpp"
#include "resource/cv/PhObjectTrackerResource.hpp"
#include "resource/cv/PhTrackingZoneResource.hpp"
#include "resource/texture/PhPaintMaskResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/nodes/cv/PhObjectsFilterNode.hpp"
#include "scene/graph/nodes/cv/PhTrackObjectsNode.hpp"
#include "scene/graph/nodes/device/PhObjectSensorNode.hpp"
#include "scene/graph/nodes/math/PhOneEuroNode.hpp"
#include "scene/graph/nodes/network/PhObjectOscSendNode.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <random>
#include <set>
#include <thread>

#include <gtest/gtest.h>

// A room made up for the purpose: circles for people, lines for walls, and a
// scanner that finds the first thing along each beam by working it out, none of
// it going through what is being tested.
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kPersonRadius = 0.2f;

struct Person {
  float x = 0.0f;
  float z = 0.0f;
  float radius = kPersonRadius;
};

struct Wall {
  float ax, az, bx, bz;
};

struct Room {
  std::vector<Person> people;
  std::vector<Wall> walls;
};

// A UST's beams: 270 degrees in quarter-degree steps.
PhLaserScanFrame scanOf(const Room &room, const PhScanPlacement &place,
                        float noise = 0.0f, std::mt19937 *random = nullptr) {
  PhLaserScanFrame scan;
  scan.angleIncrement = 0.25f * kPi / 180.0f;
  scan.angleMin = -135.0f * kPi / 180.0f;
  scan.minRange = 0.02f;
  scan.maxRange = 30.0f;
  scan.ranges.resize(1081);
  std::normal_distribution<float> grain(0.0f, 1.0f);
  // A node turned by yaw about y looks along (sin yaw, cos yaw) on the plane,
  // and its left is (-cos yaw, sin yaw).
  const float yaw = place.yaw * kPi / 180.0f;
  const float forwardX = std::sin(yaw);
  const float forwardZ = std::cos(yaw);
  const float leftX = -std::cos(yaw);
  const float leftZ = std::sin(yaw);
  for (size_t i = 0; i < scan.ranges.size(); ++i) {
    const float angle =
        scan.angleMin + scan.angleIncrement * static_cast<float>(i);
    const float along = std::cos(angle);
    const float across = (place.flipped ? -1.0f : 1.0f) * std::sin(angle);
    const float dx = forwardX * along + leftX * across;
    const float dz = forwardZ * along + leftZ * across;
    float best = 0.0f;
    const auto consider = [&](float t) {
      if (t > scan.minRange && (best == 0.0f || t < best))
        best = t;
    };
    for (const Person &person : room.people) {
      const float ox = place.x - person.x;
      const float oz = place.z - person.z;
      const float b = ox * dx + oz * dz;
      const float c = ox * ox + oz * oz - person.radius * person.radius;
      const float d = b * b - c;
      if (d >= 0.0f)
        consider(-b - std::sqrt(d));
    }
    for (const Wall &wall : room.walls) {
      const float wx = wall.bx - wall.ax;
      const float wz = wall.bz - wall.az;
      const float denominator = dx * wz - dz * wx;
      if (std::abs(denominator) < 1e-6f)
        continue;
      const float ax = wall.ax - place.x;
      const float az = wall.az - place.z;
      const float t = (ax * wz - az * wx) / denominator;
      const float s = (ax * dz - az * dx) / denominator;
      if (s >= 0.0f && s <= 1.0f)
        consider(t);
    }
    if (best > 0.0f && random)
      best += grain(*random) * noise;
    scan.ranges[i] = best;
  }
  return scan;
}

// The groups a scanner makes of a room.
std::vector<PhPointGroup> groupsOf(const Room &room,
                                   const PhScanPlacement &place,
                                   float noise = 0.0f,
                                   std::mt19937 *random = nullptr) {
  std::vector<PhVector2f> points;
  phPlaceScan(scanOf(room, place, noise, random), place, {}, 0.0f, points);
  return phGroupPoints(points, 0.2f, 3);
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

TEST(PhScanPlacing, AReturnIsWhereTheScannerSawIt) {
  // Written out: a scanner at (1, 2) looking along +x sees something 3 m ahead.
  PhLaserScanFrame scan;
  scan.ranges = {3.0f};
  scan.angleMin = 0.0f;
  scan.angleIncrement = 0.0f;
  PhScanPlacement place;
  place.x = 1.0f;
  place.z = 2.0f;
  place.yaw = 90.0f;
  std::vector<PhVector2f> points;
  phPlaceScan(scan, place, {}, 0.0f, points);
  ASSERT_EQ(points.size(), 1u);
  EXPECT_NEAR(points[0].x(), 4.0f, 1e-4f);
  EXPECT_NEAR(points[0].y(), 2.0f, 1e-4f);

  // Its left is then +z (from above, looking right, left is up): a beam 90
  // degrees round has gone that way.
  scan.angleMin = kPi / 2.0f;
  points.clear();
  phPlaceScan(scan, place, {}, 0.0f, points);
  EXPECT_NEAR(points[0].x(), 1.0f, 1e-4f);
  EXPECT_NEAR(points[0].y(), 5.0f, 1e-4f);

  // Upside down, the same beam goes the other way.
  place.flipped = true;
  points.clear();
  phPlaceScan(scan, place, {}, 0.0f, points);
  EXPECT_NEAR(points[0].x(), 1.0f, 1e-4f);
  EXPECT_NEAR(points[0].y(), -1.0f, 1e-4f);
}

TEST(PhScanPlacing, AgreesWithTheCloudAScanMakesOfItself) {
  // The Sensor component shows a scan through this: at a node with the same
  // place, the same returns are in the same place.
  Room room;
  room.people = {{2.0f, 3.0f}, {-1.0f, 4.0f}};
  PhScanPlacement place;
  const PhLaserScanFrame scan = scanOf(room, place);
  std::vector<PhVector2f> points;
  phPlaceScan(scan, place, {}, 0.0f, points);
  const PhPointCloud cloud = PhRangeOps::scanToPointCloud(scan);
  ASSERT_EQ(cloud.getPointCount(), points.size());
  ASSERT_GT(points.size(), 10u);
  const auto *packed = reinterpret_cast<const PhPointCloud::PackedPoint *>(
      cloud.getPointData().data());
  for (size_t i = 0; i < points.size(); ++i) {
    EXPECT_NEAR(packed[i].position.x(), points[i].x(), 1e-4f);
    EXPECT_NEAR(packed[i].position.z(), points[i].y(), 1e-4f);
  }
}

TEST(PhPointGrouping, CloseThingsAreOneAndFarThingsAreTwo) {
  std::vector<PhVector2f> points;
  for (int i = 0; i < 10; ++i)
    points.emplace_back(static_cast<float>(i) * 0.05f, 0.0f);
  for (int i = 0; i < 6; ++i)
    points.emplace_back(5.0f + static_cast<float>(i) * 0.05f, 1.0f);
  const auto groups = phGroupPoints(points, 0.2f, 3);
  ASSERT_EQ(groups.size(), 2u);
  EXPECT_EQ(groups[0].points, 10);
  EXPECT_NEAR(groups[0].centre.x(), 0.225f, 1e-4f);
  EXPECT_NEAR(groups[0].max.x(), 0.45f, 1e-4f);
  EXPECT_EQ(groups[1].points, 6);
  EXPECT_NEAR(groups[1].centre.y(), 1.0f, 1e-4f);
}

TEST(PhPointGrouping, AStrayPointIsNothing) {
  const std::vector<PhVector2f> points = {
      {0.0f, 0.0f}, {5.0f, 5.0f}, {5.1f, 5.0f}};
  EXPECT_TRUE(phGroupPoints(points, 0.2f, 3).empty());
}

TEST(PhPointGrouping, TheEdgeOfAGroupBelongsToIt) {
  // The last point has too few neighbours to carry on from, but it is in reach
  // of one that does, whichever is looked at first.
  const std::vector<PhVector2f> points = {
      {0.5f, 0.0f}, {0.0f, 0.0f}, {0.1f, 0.0f}, {0.2f, 0.0f}, {0.35f, 0.0f}};
  const auto groups = phGroupPoints(points, 0.15f, 3);
  ASSERT_EQ(groups.size(), 1u);
  EXPECT_EQ(groups[0].points, 5);
}

TEST(PhPointGrouping, ALineLongerThanACellIsOneGroup) {
  // Crossing the cells it is looked up by, and negative as well.
  std::vector<PhVector2f> points;
  for (int i = -200; i < 200; ++i)
    points.emplace_back(static_cast<float>(i) * 0.05f, -3.0f);
  const auto groups = phGroupPoints(points, 0.2f, 3);
  ASSERT_EQ(groups.size(), 1u);
  EXPECT_EQ(groups[0].points, 400);
}

TEST(PhScanBackground, WhatIsAlwaysThereIsLeftOut) {
  Room empty;
  empty.walls = {{-10.0f, 6.0f, 10.0f, 6.0f}};
  PhScanPlacement place;
  std::mt19937 random(3);
  std::vector<std::vector<float>> learned;
  for (int i = 0; i < 40; ++i)
    learned.push_back(scanOf(empty, place, 0.01f, &random).ranges);
  const std::vector<float> background = phLearnScanBackground(learned);

  Room withSomeone = empty;
  withSomeone.people = {{1.0f, 3.0f}};
  std::vector<PhVector2f> kept, dropped;
  phPlaceScan(scanOf(withSomeone, place, 0.01f, &random), place, background,
              0.05f, kept, &dropped);
  // Only the person's near side, and nearly all the wall went.
  const auto groups = phGroupPoints(kept, 0.2f, 3);
  ASSERT_EQ(groups.size(), 1u);
  EXPECT_NEAR(groups[0].centre.x(), 1.0f, 0.1f);
  EXPECT_NEAR(groups[0].centre.y(), 2.85f, 0.15f);
  EXPECT_GT(dropped.size(), 300u);
  EXPECT_LT(kept.size(), 40u);
}

TEST(PhScanBackground, AScannerThatSeesNothingThereStillSeesWhatComes) {
  Room empty;
  PhScanPlacement place;
  const std::vector<float> background = phLearnScanBackground(
      std::vector<std::vector<float>>{scanOf(empty, place).ranges});
  ASSERT_EQ(background.size(), 1081u);
  EXPECT_EQ(background[500], 0.0f);
  Room someone;
  someone.people = {{0.0f, 3.0f}};
  std::vector<PhVector2f> kept;
  phPlaceScan(scanOf(someone, place), place, background, 0.05f, kept);
  EXPECT_GT(kept.size(), 3u);
}

TEST(PhTracker, SomeoneNewCountsOnlyOnceTheyHaveStayed) {
  PhObjectTracker tracker;
  tracker.options.appearTime = 0.2f;
  const PhPointGroup group{{1.0f, 2.0f}, {0.9f, 2.0f}, {1.1f, 2.1f}, 10};
  EXPECT_TRUE(tracker.update(std::span(&group, 1), 0.025f).empty());
  for (int i = 0; i < 6; ++i)
    EXPECT_TRUE(tracker.update(std::span(&group, 1), 0.025f).empty()) << i;
  std::vector<PhTrackedObject> objects;
  for (int i = 0; i < 4; ++i)
    objects = tracker.update(std::span(&group, 1), 0.025f);
  ASSERT_EQ(objects.size(), 1u);
  EXPECT_EQ(objects[0].id, 1);
  EXPECT_NEAR(objects[0].position.x(), 1.0f, 0.01f);
  EXPECT_NEAR(objects[0].position.z(), 2.0f, 0.01f);
  EXPECT_NEAR(objects[0].width, 0.2f, 1e-3f);
  EXPECT_NEAR(objects[0].depth, 0.1f, 1e-3f);
  EXPECT_TRUE(objects[0].seen);
}

TEST(PhTracker, ABlipIsNothingAtAll) {
  PhObjectTracker tracker;
  const PhPointGroup group{{1.0f, 2.0f}, {1.0f, 2.0f}, {1.0f, 2.0f}, 3};
  tracker.update(std::span(&group, 1), 0.025f);
  for (int i = 0; i < 80; ++i)
    EXPECT_TRUE(tracker.update({}, 0.025f).empty());
  // And what came next has the next number: nothing is used twice.
  std::vector<PhTrackedObject> objects;
  for (int i = 0; i < 12; ++i)
    objects = tracker.update(std::span(&group, 1), 0.025f);
  ASSERT_EQ(objects.size(), 1u);
  EXPECT_GT(objects[0].id, 1);
}

TEST(PhTracker, ItFollowsAndKnowsHowFast) {
  PhObjectTracker tracker;
  std::vector<PhTrackedObject> objects;
  constexpr float kDt = 0.025f;
  std::mt19937 random(5);
  std::normal_distribution<float> grain(0.0f, 0.02f);
  for (int i = 0; i < 120; ++i) {
    const float x = 1.4f * static_cast<float>(i) * kDt + grain(random);
    const float z = -0.5f * static_cast<float>(i) * kDt + grain(random);
    const PhPointGroup group{{x, z}, {x, z}, {x, z}, 5};
    objects = tracker.update(std::span(&group, 1), kDt);
  }
  ASSERT_EQ(objects.size(), 1u);
  EXPECT_NEAR(objects[0].velocity.x(), 1.4f, 0.15f);
  EXPECT_NEAR(objects[0].velocity.z(), -0.5f, 0.15f);
  EXPECT_NEAR(objects[0].position.x(), 1.4f * 119.0f * kDt, 0.05f);
  EXPECT_EQ(objects[0].motion, PhObjectMotion::Moving);
}

TEST(PhTracker, TwoPeoplePassingKeepTheirNames) {
  // Head on, on one scanner, close enough at the crossing that one is in front
  // of the other for a moment. With noise, every draw.
  for (uint32_t seed = 1; seed <= 12; ++seed) {
    std::mt19937 random(seed);
    PhObjectTracker tracker;
    PhScanPlacement place;
    int idGoingRight = 0;
    int idGoingLeft = 0;
    constexpr float kDt = 0.025f;
    for (int i = 0; i < 280; ++i) {
      const float t = static_cast<float>(i) * kDt;
      Room room;
      const float rightX = -4.0f + 1.2f * t;
      const float leftX = 4.0f - 1.2f * t;
      room.people = {{rightX, 3.0f}, {leftX, 3.7f}};
      const auto objects =
          tracker.update(groupsOf(room, place, 0.01f, &random), kDt);
      if (i == 40) {
        ASSERT_EQ(objects.size(), 2u) << seed;
        idGoingRight = nearestTo(objects, rightX, 3.0f)->id;
        idGoingLeft = nearestTo(objects, leftX, 3.7f)->id;
        ASSERT_NE(idGoingRight, idGoingLeft);
      }
      // Well before and well after the crossing they have to be the same two.
      if (i > 40 && (i < 100 || i > 180)) {
        ASSERT_EQ(objects.size(), 2u) << "seed " << seed << " step " << i;
        EXPECT_EQ(nearestTo(objects, rightX, 3.0f)->id, idGoingRight)
            << "seed " << seed << " step " << i;
        EXPECT_EQ(nearestTo(objects, leftX, 3.7f)->id, idGoingLeft)
            << "seed " << seed << " step " << i;
      }
    }
  }
}

TEST(PhTracker, TwoPeopleCloseEnoughToBeOneGroupForAMoment) {
  // Passing so close that their returns join up: one group for two, then two
  // again. How often they come out with their own names is reported, not
  // promised.
  int kept = 0;
  constexpr int kDraws = 12;
  for (uint32_t seed = 1; seed <= kDraws; ++seed) {
    std::mt19937 random(seed);
    PhObjectTracker tracker;
    PhScanPlacement place;
    constexpr float kDt = 0.025f;
    int a = 0, b = 0;
    bool same = true;
    for (int i = 0; i < 280; ++i) {
      const float t = static_cast<float>(i) * kDt;
      Room room;
      const float rightX = -4.0f + 1.2f * t;
      const float leftX = 4.0f - 1.2f * t;
      room.people = {{rightX, 3.0f}, {leftX, 3.5f}};
      const auto objects =
          tracker.update(groupsOf(room, place, 0.01f, &random), kDt);
      if (i == 40) {
        ASSERT_EQ(objects.size(), 2u);
        a = nearestTo(objects, rightX, 3.0f)->id;
        b = nearestTo(objects, leftX, 3.5f)->id;
      }
      if (i == 240) {
        ASSERT_GE(objects.size(), 2u);
        same = nearestTo(objects, rightX, 3.0f)->id == a &&
               nearestTo(objects, leftX, 3.5f)->id == b;
      }
    }
    kept += same ? 1 : 0;
  }
  std::printf("Passing close enough to join up: kept their names %d of %d\n",
              kept, kDraws);
}

TEST(PhTracker, TheNearerOfTwoIsNotAlwaysTheRightOne) {
  // Taking each object in turn gives the first its nearest, which here is the
  // second's only choice. Only taken together do both come out right.
  PhObjectTracker tracker;
  tracker.options.trackDistance = 0.5f;
  tracker.options.appearTime = 0.0f;
  const std::vector<PhPointGroup> first = {
      {{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, 5},
      {{0.45f, 0.0f}, {0.45f, 0.0f}, {0.45f, 0.0f}, 5}};
  tracker.update(first, 0.025f);
  const auto settled = tracker.update(first, 0.0f);
  ASSERT_EQ(settled.size(), 2u);
  const int a = settled[0].position.x() < 0.2f ? settled[0].id : settled[1].id;
  const int b = settled[0].position.x() < 0.2f ? settled[1].id : settled[0].id;
  // 0.3 is a's nearest, and all b can reach. Given to a, b has lost its way and
  // there is someone new at -0.4.
  const std::vector<PhPointGroup> next = {
      {{0.3f, 0.0f}, {0.3f, 0.0f}, {0.3f, 0.0f}, 5},
      {{-0.4f, 0.0f}, {-0.4f, 0.0f}, {-0.4f, 0.0f}, 5}};
  const auto moved = tracker.update(next, 0.0f);
  ASSERT_EQ(moved.size(), 2u);
  for (const PhTrackedObject &object : moved) {
    if (object.id == a)
      EXPECT_LT(object.position.x(), 0.0f);
    else if (object.id == b)
      EXPECT_GT(object.position.x(), 0.2f);
    else
      FAIL() << "a new id: " << object.id;
  }
}

TEST(PhTracker, WhoIsAlreadyFollowedComesBeforeWhatIsNew) {
  PhObjectTracker tracker;
  const PhPointGroup there{{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}, 5};
  for (int i = 0; i < 12; ++i)
    tracker.update(std::span(&there, 1), 0.025f);
  ASSERT_EQ(tracker.objects().size(), 1u);
  const int id = tracker.objects()[0].id;

  // Something new beside them, not yet counted.
  const std::vector<PhPointGroup> both = {
      there, {{0.3f, 0.0f}, {0.3f, 0.0f}, {0.3f, 0.0f}, 5}};
  tracker.update(both, 0.025f);
  // Then one group, nearer the new thing. It is still the one being followed.
  const PhPointGroup between{{0.2f, 0.0f}, {0.2f, 0.0f}, {0.2f, 0.0f}, 5};
  const auto objects = tracker.update(std::span(&between, 1), 0.025f);
  ASSERT_EQ(objects.size(), 1u);
  EXPECT_EQ(objects[0].id, id);
  EXPECT_TRUE(objects[0].seen);
}

TEST(PhTracker, SomeonePassingBehindSomeoneElseStaysThemselves) {
  // Seen from one scanner, the near one's shadow hides the far one for well
  // over a second, which is what a longer lostTime is for.
  PhObjectTracker tracker;
  tracker.options.lostTime = 2.0f;
  PhScanPlacement place;
  std::mt19937 random(11);
  constexpr float kDt = 0.025f;
  int farId = 0;
  int hiddenFor = 0;
  bool wentHidden = false;
  for (int i = 0; i < 240; ++i) {
    const float t = static_cast<float>(i) * kDt;
    const float farX = -3.0f + 1.0f * t;
    Room room;
    room.people = {{0.0f, 2.0f, 0.25f}, {farX, 5.0f}};
    const auto groups = groupsOf(room, place, 0.01f, &random);
    if (groups.size() == 1) {
      ++hiddenFor;
      wentHidden = true;
    }
    const auto objects = tracker.update(groups, kDt);
    if (i == 20) {
      ASSERT_EQ(objects.size(), 2u);
      farId = nearestTo(objects, farX, 5.0f)->id;
    }
    if (i > 20) {
      ASSERT_EQ(objects.size(), 2u) << "step " << i;
      const PhTrackedObject *far = nearestTo(objects, farX, 5.0f);
      EXPECT_EQ(far->id, farId) << "step " << i;
    }
  }
  EXPECT_TRUE(wentHidden);
  EXPECT_GT(hiddenFor, 5) << "the test has to hide someone";
}

TEST(PhTracker, HiddenIsSaidAndGoneIsGone) {
  PhObjectTracker tracker;
  tracker.options.lostTime = 0.5f;
  const PhPointGroup group{{1.0f, 2.0f}, {1.0f, 2.0f}, {1.0f, 2.0f}, 5};
  for (int i = 0; i < 20; ++i)
    tracker.update(std::span(&group, 1), 0.025f);
  ASSERT_EQ(tracker.objects().size(), 1u);
  EXPECT_TRUE(tracker.objects()[0].seen);

  auto objects = tracker.update({}, 0.2f);
  ASSERT_EQ(objects.size(), 1u);
  EXPECT_FALSE(objects[0].seen);
  EXPECT_TRUE(tracker.update({}, 0.4f).empty());
}

TEST(PhTracker, StoppingIsNoticedInItsStages) {
  PhObjectTracker tracker;
  tracker.options.settleTime = 0.5f;
  tracker.options.stopTime = 2.0f;
  constexpr float kDt = 0.025f;
  float x = 0.0f;
  std::mt19937 random(2);
  std::normal_distribution<float> grain(0.0f, 0.01f);
  const auto step = [&]() {
    const float at = x + grain(random);
    const PhPointGroup group{{at, 0.0f}, {at, 0.0f}, {at, 0.0f}, 5};
    return tracker.update(std::span(&group, 1), kDt);
  };
  for (int i = 0; i < 80; ++i) {
    x += 1.2f * kDt;
    step();
  }
  ASSERT_EQ(tracker.objects().size(), 1u);
  EXPECT_EQ(tracker.objects()[0].motion, PhObjectMotion::Moving);

  // Stands still. Moving is still what it is at first, then settling, then
  // stopped.
  std::map<PhObjectMotion, float> firstAt;
  float time = 0.0f;
  for (int i = 0; i < 160; ++i) {
    const auto objects = step();
    time += kDt;
    ASSERT_EQ(objects.size(), 1u);
    if (!firstAt.contains(objects[0].motion))
      firstAt[objects[0].motion] = time;
  }
  ASSERT_TRUE(firstAt.contains(PhObjectMotion::Settling));
  ASSERT_TRUE(firstAt.contains(PhObjectMotion::Stopped));
  EXPECT_GT(firstAt[PhObjectMotion::Settling], 0.5f);
  EXPECT_NEAR(firstAt[PhObjectMotion::Stopped] -
                  firstAt[PhObjectMotion::Settling],
              1.5f, 0.1f);

  // And off again.
  for (int i = 0; i < 40; ++i) {
    x += 1.2f * kDt;
    step();
  }
  EXPECT_EQ(tracker.objects()[0].motion, PhObjectMotion::Moving);
}

TEST(PhTracker, TwoScannersOnOnePersonMakeOnePerson) {
  // From opposite sides, each seeing a side: together their middle is the
  // person's.
  const Room room{{{1.0f, 3.0f}}, {}};
  PhScanPlacement one;
  PhScanPlacement other;
  other.z = 6.0f;
  other.x = 1.0f;
  other.yaw = 180.0f;
  std::vector<PhVector2f> points;
  phPlaceScan(scanOf(room, one), one, {}, 0.0f, points);
  const auto oneAlone = phGroupPoints(points, 0.2f, 3);
  phPlaceScan(scanOf(room, other), other, {}, 0.0f, points);
  const auto groups = phGroupPoints(points, 0.3f, 3);
  ASSERT_EQ(oneAlone.size(), 1u);
  ASSERT_EQ(groups.size(), 1u);
  EXPECT_NEAR(groups[0].centre.x(), 1.0f, 0.05f);
  EXPECT_LT(std::abs(groups[0].centre.y() - 3.0f),
            std::abs(oneAlone[0].centre.y() - 3.0f));
  EXPECT_NEAR(groups[0].centre.y(), 3.0f, 0.05f);
}

TEST(PhOneEuro, StillIsSteadyAndQuickIsNotLate) {
  std::mt19937 random(1);
  std::normal_distribution<float> grain(0.0f, 0.02f);
  constexpr float kDt = 1.0f / 60.0f;
  PhOneEuroFilter filter;
  double raw = 0.0;
  double filtered = 0.0;
  for (int i = 0; i < 600; ++i) {
    const float noise = grain(random);
    const float out = filter(noise, kDt, 1.0f, 0.5f);
    if (i > 60) {
      raw += noise * noise;
      filtered += out * out;
    }
  }
  EXPECT_LT(filtered, raw / 10.0);

  // A step up: most of the way there in a tenth of a second, which a low pass
  // as steady as that would not be.
  float out = 0.0f;
  for (int i = 0; i < 6; ++i)
    out = filter(1.0f, kDt, 1.0f, 0.5f);
  EXPECT_GT(out, 0.8f);
}

namespace {

class FakeScanner final : public PhSensorSourceResource {
public:
  FakeScanner() { setSensors({scan}); }
  std::shared_ptr<PhLaserScanSensor> scan =
      std::make_shared<PhLaserScanSensor>("Scan");
};

// A scanner publishing its view of a room for as long as it lives.
class Scanning {
public:
  Scanning(std::shared_ptr<FakeScanner> device, PhScanPlacement place,
           std::function<Room()> room)
      : device(std::move(device)) {
    _thread = std::jthread(
        [this, place, room = std::move(room)](std::stop_token stop) {
          while (!stop.stop_requested()) {
            this->device->scan->publish(scanOf(room(), place));
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
          }
        });
  }
  std::shared_ptr<FakeScanner> device;

private:
  std::jthread _thread;
};

bool waitFor(const std::function<bool()> &condition, double seconds = 6.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

std::shared_ptr<PhObjectSensor> objectsOf(PhObjectTrackerResource &tracker) {
  return tracker.find<PhObjectSensor>("Objects");
}

size_t objectCount(PhObjectTrackerResource &tracker) {
  const auto frame = objectsOf(tracker)->latest();
  return frame ? frame->objects.size() : 0;
}

} // namespace

TEST(PhObjectTrackerAsset, ScannersInTwoPlacesSeeOneRoom) {
  auto first = std::make_shared<FakeScanner>();
  auto second = std::make_shared<FakeScanner>();
  const Room room{{{2.0f, 3.0f}}, {}};
  PhScanPlacement a;
  PhScanPlacement b;
  b.x = 5.0f;
  b.z = 3.0f;
  b.yaw = 270.0f;
  Scanning scanningA(first, a, [&] { return room; });
  Scanning scanningB(second, b, [&] { return room; });

  PhObjectTrackerResource tracker;
  tracker.setSources({first, second});
  tracker.setPlacements(
      {PhVector3f(a.x, a.z, a.yaw), PhVector3f(b.x, b.z, b.yaw)});
  tracker.setGroupDistance(0.3f);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) == 1; }))
      << tracker.getStatus().message;
  EXPECT_TRUE(tracker.isStreaming());
  const auto frame = objectsOf(tracker)->latest();
  EXPECT_NEAR(frame->objects[0].position.x(), 2.0f, 0.12f);
  EXPECT_NEAR(frame->objects[0].position.z(), 3.0f, 0.12f);
  EXPECT_EQ(frame->objects[0].position.y(), 0.0f);

  // What is left of the scans, in the frame this kind has: x forward, y left.
  const auto returned = tracker.find<PhPointCloudSensor>("Returns")->latest();
  ASSERT_TRUE(returned);
  EXPECT_GT(returned->points->getPointCount(), 10u);

  // A picture from above, with something on it.
  ASSERT_TRUE(waitFor([&] {
    return tracker.find<PhCameraSensor>("Map")->latest() != nullptr;
  }));
  const auto picture = tracker.find<PhCameraSensor>("Map")->latest()->image;
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(picture->width(), picture->height());
  int bright = 0;
  for (int i = 0; i < picture->width() * picture->height(); ++i)
    bright += picture->data()[i * 4] > 80 || picture->data()[i * 4 + 1] > 80 ||
              picture->data()[i * 4 + 2] > 80;
  EXPECT_GT(bright, 30);

  EXPECT_TRUE(waitFor([&] {
    return tracker.getStatus().message.find("2 of 2") != std::string::npos;
  })) << tracker.getStatus().message;
  tracker.disable();
  EXPECT_FALSE(tracker.isStreaming());
}

TEST(PhObjectTrackerAsset, AFlippedScannerIsTheOtherWayRound) {
  auto device = std::make_shared<FakeScanner>();
  const Room room{{{2.0f, 3.0f}}, {}};
  PhScanPlacement upsideDown;
  upsideDown.flipped = true;
  Scanning scanning(device, upsideDown, [&] { return room; });
  PhObjectTrackerResource tracker;
  tracker.setSources({device});
  tracker.setFlipped({true});
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) == 1; }))
      << tracker.getStatus().message;
  EXPECT_NEAR(objectsOf(tracker)->latest()->objects[0].position.x(), 2.0f,
              0.15f);
  tracker.disable();
}

TEST(PhObjectTrackerAsset, TheBackgroundIsLearnedThenLeftOut) {
  auto device = std::make_shared<FakeScanner>();
  std::mutex mutex;
  Room room;
  room.walls = {{-8.0f, 6.0f, 8.0f, 6.0f}, {-8.0f, -3.0f, -8.0f, 6.0f}};
  const auto current = [&] {
    std::lock_guard lock(mutex);
    return room;
  };
  PhScanPlacement place;
  Scanning scanning(device, place, current);
  PhObjectTrackerResource tracker;
  tracker.setSources({device});
  tracker.enable();
  // The walls are objects until it knows better.
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) >= 1; }))
      << tracker.getStatus().message;

  tracker.learnBackground();
  EXPECT_TRUE(tracker.isLearning());
  ASSERT_TRUE(waitFor([&] { return !tracker.isLearning(); }))
      << tracker.getStatus().message;
  EXPECT_FALSE(tracker.getBackground().empty());
  EXPECT_TRUE(waitFor([&] { return objectCount(tracker) == 0; }));

  {
    std::lock_guard lock(mutex);
    room.people = {{1.0f, 3.0f}};
  }
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) == 1; }));
  EXPECT_NEAR(objectsOf(tracker)->latest()->objects[0].position.x(), 1.0f,
              0.12f);

  tracker.clearBackground();
  EXPECT_TRUE(waitFor([&] { return objectCount(tracker) >= 2; }));
  tracker.disable();
}

TEST(PhObjectTrackerAsset, OutsideTheAreaIsNothing) {
  auto device = std::make_shared<FakeScanner>();
  const Room room{{{1.0f, 3.0f}, {6.0f, 3.0f}}, {}};
  Scanning scanning(device, {}, [&] { return room; });
  PhObjectTrackerResource tracker;
  tracker.setSources({device});
  tracker.setAreaMin(PhVector2f(-2.0f, 0.0f));
  tracker.setAreaMax(PhVector2f(3.0f, 5.0f));
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) >= 1; }))
      << tracker.getStatus().message;
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  ASSERT_EQ(objectCount(tracker), 1u);
  EXPECT_NEAR(objectsOf(tracker)->latest()->objects[0].position.x(), 1.0f,
              0.15f);
  tracker.disable();
}

TEST(PhObjectTrackerAsset, TooBigToBeAnythingButAWallIsNothing) {
  auto device = std::make_shared<FakeScanner>();
  Room room{{{1.0f, 3.0f}}, {{-5.0f, 6.0f, 5.0f, 6.0f}}};
  Scanning scanning(device, {}, [&] { return room; });
  PhObjectTrackerResource tracker;
  tracker.setSources({device});
  tracker.setLargestObject(1.5f);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) >= 1; }))
      << tracker.getStatus().message;
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  EXPECT_EQ(objectCount(tracker), 1u);
  tracker.disable();
}

TEST(PhObjectTrackerAsset, WhenEveryScannerGoesQuietWhatItFollowedGoesToo) {
  auto device = std::make_shared<FakeScanner>();
  const Room room{{{1.0f, 3.0f}}, {}};
  auto scanning = std::make_unique<Scanning>(device, PhScanPlacement{},
                                             [&] { return room; });
  PhObjectTrackerResource tracker;
  tracker.setSources({device});
  tracker.setLostTime(0.2f);
  tracker.enable();
  ASSERT_TRUE(waitFor([&] { return objectCount(tracker) == 1; }))
      << tracker.getStatus().message;
  scanning.reset();
  // The last scan stands in for what is there until it is a second old.
  EXPECT_TRUE(waitFor([&] { return objectCount(tracker) == 0; }));
  EXPECT_TRUE(waitFor([&] { return !tracker.isStreaming(); }));
  EXPECT_TRUE(waitFor([&] {
    return tracker.getStatus().message.find("No scanner") != std::string::npos;
  })) << tracker.getStatus().message;
  tracker.disable();
}

TEST(PhObjectTrackerAsset, ItsSettingsSurviveAnAsset) {
  PhObjectTrackerResource tracker;
  tracker.setPlacements(
      {PhVector3f(1.0f, 2.0f, 30.0f), PhVector3f(4.0f, 5.0f, 60.0f)});
  tracker.setFlipped({false, true});
  tracker.setAreaMin(PhVector2f(-1.0f, -2.0f));
  tracker.setAreaMax(PhVector2f(3.0f, 4.0f));
  tracker.setGroupDistance(0.3f);
  tracker.setFewestPoints(5);
  tracker.setLargestObject(2.0f);
  tracker.setTrackDistance(0.9f);
  tracker.setAppearTime(0.4f);
  tracker.setLostTime(1.1f);
  tracker.setStopSpeed(0.2f);
  tracker.setSettleTime(0.7f);
  tracker.setStopTime(3.0f);
  tracker.setMeasurementNoise(0.08f);
  tracker.setManoeuvre(2.0f);
  tracker.setBackgroundMargin(0.1f);
  tracker.setBackground({2.0f, 1.5f, 2.5f});

  PhObjectTrackerResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(&tracker, tracker.getTypeInfo())));
  ASSERT_EQ(loaded.getPlacements().size(), 2u);
  EXPECT_FLOAT_EQ(loaded.getPlacements()[1].z(), 60.0f);
  ASSERT_EQ(loaded.getFlipped().size(), 2u);
  EXPECT_TRUE(loaded.getFlipped()[1]);
  EXPECT_FLOAT_EQ(loaded.getAreaMax().x(), 3.0f);
  EXPECT_FLOAT_EQ(loaded.getGroupDistance(), 0.3f);
  EXPECT_EQ(loaded.getFewestPoints(), 5);
  EXPECT_FLOAT_EQ(loaded.getLargestObject(), 2.0f);
  EXPECT_FLOAT_EQ(loaded.getTrackDistance(), 0.9f);
  EXPECT_FLOAT_EQ(loaded.getAppearTime(), 0.4f);
  EXPECT_FLOAT_EQ(loaded.getLostTime(), 1.1f);
  EXPECT_FLOAT_EQ(loaded.getStopSpeed(), 0.2f);
  EXPECT_FLOAT_EQ(loaded.getSettleTime(), 0.7f);
  EXPECT_FLOAT_EQ(loaded.getStopTime(), 3.0f);
  EXPECT_FLOAT_EQ(loaded.getMeasurementNoise(), 0.08f);
  EXPECT_FLOAT_EQ(loaded.getManoeuvre(), 2.0f);
  EXPECT_FLOAT_EQ(loaded.getBackgroundMargin(), 0.1f);
  EXPECT_EQ(loaded.getBackground(), tracker.getBackground());
}

namespace {

class PhObjectNodes : public ::testing::Test {
protected:
  void SetUp() override {
    // Published by hand, one at a time, so each step's answer is known.
    tracker = std::make_shared<PhObjectTrackerResource>();
  }

  // A frame as the sensor has it.
  void publish(std::vector<int> ids) {
    PhObjectFrame frame;
    frame.stamp.hostTimeNs = PhFrameStamp::now();
    for (const int id : ids) {
      PhTrackedObject object;
      object.id = id;
      object.position = PhVector3f(static_cast<float>(id), 0.0f, 2.0f * id);
      object.velocity = PhVector3f(0.5f, 0.0f, -0.25f);
      object.width = 0.4f;
      object.depth = 0.2f;
      object.height = 0.1f * static_cast<float>(id);
      object.motion = PhObjectMotion::Settling;
      frame.objects.push_back(object);
    }
    objectsOf(*tracker)->publish(std::move(frame));
  }

  std::shared_ptr<PhObjectTrackerResource> tracker;
};

} // namespace

TEST_F(PhObjectNodes, AnObjectSensorSaysWhoIsThereAndWhoCameAndWent) {
  PhObjectSensorNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(tracker));
  publish({7, 9});
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 2.0);
  const auto rows = node.findOutput("objects")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->shape(), (std::vector<int64_t>{2, 14}));
  const float *values = rows->floatData();
  EXPECT_FLOAT_EQ(values[0], 7.0f);
  EXPECT_FLOAT_EQ(values[1], 7.0f);
  EXPECT_FLOAT_EQ(values[2], 14.0f);
  EXPECT_FLOAT_EQ(values[3], 0.5f);
  EXPECT_FLOAT_EQ(values[4], -0.25f);
  EXPECT_FLOAT_EQ(values[5], 0.4f);
  EXPECT_FLOAT_EQ(values[6], 0.2f);
  EXPECT_FLOAT_EQ(values[7], 1.0f);
  EXPECT_FLOAT_EQ(values[8], 0.7f);
  EXPECT_FLOAT_EQ(values[14], 9.0f) << "the second row";
  EXPECT_TRUE(node.findOutput("frame")->value().getAs<PhObjectFrame>());
  EXPECT_DOUBLE_EQ(node.findOutput("id")->value().toReal(), 7.0);

  // Each comes out on a step of its own, the id with it.
  const auto pulses = [&](const char *name) {
    return node.findOutput(name)->revision();
  };
  const uint64_t appeared = pulses("appeared");
  node.process();
  EXPECT_EQ(pulses("appeared"), appeared + 1);
  EXPECT_DOUBLE_EQ(node.findOutput("id")->value().toReal(), 9.0);
  node.process();
  EXPECT_EQ(pulses("appeared"), appeared + 1);

  const uint64_t disappeared = pulses("disappeared");
  publish({9, 11});
  node.process();
  EXPECT_EQ(pulses("appeared"), appeared + 2);
  EXPECT_DOUBLE_EQ(node.findOutput("id")->value().toReal(), 11.0);
  node.process();
  EXPECT_EQ(pulses("disappeared"), disappeared + 1);
  EXPECT_DOUBLE_EQ(node.findOutput("id")->value().toReal(), 7.0);
  publish({});
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 0.0);
}

TEST_F(PhObjectNodes, ObjectsGoOutByOsc) {
  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.open(PhIpAddress::Family::IPv4));
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  receiver.setBlocking(false);

  PhObjectOscSendNode node;
  node.setPort(receiver.localEndpoint().port());
  node.setAddress("/person");
  node.setArguments("{id} {x} {z} {vx} {vz} {width} {depth} {motion} fixed 2");
  node.setNormalized(true);
  node.setAreaMin(PhVector2f(-1.0f, 0.0f));
  node.setAreaMax(PhVector2f(3.0f, 8.0f));
  node.onStart();

  PhObjectFrame frame;
  PhTrackedObject object;
  object.id = 5;
  object.position = PhVector3f(1.0f, 0.0f, 2.0f);
  object.velocity = PhVector3f(2.0f, 0.0f, -4.0f);
  object.width = 1.0f;
  object.depth = 2.0f;
  object.motion = PhObjectMotion::Stopped;
  frame.objects = {object, object};
  frame.objects[1].id = 6;
  node.findInput("frame")->setValue(
      PhVariant(std::make_shared<PhObjectFrame>(frame)));
  node.process();
  EXPECT_TRUE(node.findOutput("success")->value().toBool());

  char buffer[2048];
  PhEndpoint from;
  long got = -1;
  ASSERT_TRUE(waitFor([&] {
    got = receiver.receiveFrom(buffer, sizeof(buffer), from);
    return got > 0;
  }));
  std::vector<PhOscMessage> messages;
  ASSERT_TRUE(phOscDecode(std::string_view(buffer, got), messages));
  ASSERT_EQ(messages.size(), 2u);
  EXPECT_EQ(messages[0].address, "/person");
  const auto &arguments = messages[0].arguments;
  ASSERT_EQ(arguments.size(), 10u);
  EXPECT_EQ(static_cast<int>(arguments[0].toReal()), 5);
  EXPECT_NEAR(arguments[1].toReal(), 0.5, 1e-5);  // 1 in -1..3
  EXPECT_NEAR(arguments[2].toReal(), 0.25, 1e-5); // 2 in 0..8
  EXPECT_NEAR(arguments[3].toReal(), 0.5, 1e-5);  // 2 of a width of 4
  EXPECT_NEAR(arguments[4].toReal(), -0.5, 1e-5); // -4 of a depth of 8
  EXPECT_NEAR(arguments[5].toReal(), 0.25, 1e-5);
  EXPECT_NEAR(arguments[6].toReal(), 0.25, 1e-5);
  EXPECT_EQ(static_cast<int>(arguments[7].toReal()), 2);
  EXPECT_EQ(arguments[8].toString(), "fixed");
  EXPECT_EQ(static_cast<int>(arguments[9].toReal()), 2);
  EXPECT_EQ(static_cast<int>(messages[1].arguments[0].toReal()), 6);
  node.onStop();
}

TEST_F(PhObjectNodes, ManyObjectsGoInSeveralBundles) {
  // A datagram over the path's limit goes in pieces, and one lost piece loses
  // it.
  PhUdpSocket receiver;
  ASSERT_TRUE(receiver.open(PhIpAddress::Family::IPv4));
  ASSERT_TRUE(receiver.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  receiver.setBlocking(false);
  PhObjectOscSendNode node;
  node.setPort(receiver.localEndpoint().port());
  node.setArguments("{id} {x} {z} {vx} {vz} {width} {depth}");
  node.onStart();
  PhObjectFrame frame;
  for (int i = 0; i < 60; ++i) {
    PhTrackedObject object;
    object.id = i;
    frame.objects.push_back(object);
  }
  node.findInput("frame")->setValue(
      PhVariant(std::make_shared<PhObjectFrame>(frame)));
  node.process();
  char buffer[4096];
  PhEndpoint from;
  std::vector<int> ids;
  int packets = 0;
  waitFor([&] {
    const long got = receiver.receiveFrom(buffer, sizeof(buffer), from);
    if (got > 0) {
      EXPECT_LE(got, 1400);
      ++packets;
      std::vector<PhOscMessage> messages;
      EXPECT_TRUE(phOscDecode(std::string_view(buffer, got), messages));
      for (const auto &message : messages)
        ids.push_back(static_cast<int>(message.arguments[0].toReal()));
    }
    return ids.size() == 60;
  });
  ASSERT_EQ(ids.size(), 60u);
  EXPECT_GT(packets, 1);
  for (int i = 0; i < 60; ++i)
    EXPECT_EQ(ids[i], i);
  node.onStop();
}

TEST(PhOneEuroNodeTest, ANumberAndAVectorBothComeThrough) {
  PhOneEuroNode node;
  node.onStart();
  node.findInput("value")->setValue(PhVariant(2.0));
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("out")->value().toReal(), 2.0);

  node.onStart();
  node.findInput("value")->setValue(
      PhVariant(std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f)));
  node.process();
  const auto first = node.findOutput("out")->value().getAs<PhVector3f>();
  ASSERT_TRUE(first);
  EXPECT_FLOAT_EQ(first->z(), 3.0f);

  // A jump some time later is smoothed, on each channel by itself.
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  node.setBeta(0.0f);
  node.findInput("value")->setValue(
      PhVariant(std::make_shared<PhVector3f>(2.0f, 2.0f, 3.0f)));
  node.process();
  const auto second = node.findOutput("out")->value().getAs<PhVector3f>();
  ASSERT_TRUE(second);
  EXPECT_GT(second->x(), 1.0f);
  EXPECT_LT(second->x(), 1.5f);
  EXPECT_FLOAT_EQ(second->y(), 2.0f);
}

// ── Zones ──────────────────────────────────────────────────────────────────

namespace {

PhTrackingZone boxAt(float x, float z, float width, float depth,
                     float yaw = 0.0f) {
  PhTrackingZone zone;
  zone.position = PhVector3f(x, 0.0f, z);
  zone.size = PhVector3f(width, 2.0f, depth);
  zone.yaw = yaw;
  return zone;
}

PhTrackingZone ringAt(float x, float z, float radius, float inner,
                      float from = 0.0f, float to = 0.0f) {
  PhTrackingZone zone;
  zone.shape = PhZoneShape::Cylinder;
  zone.position = PhVector3f(x, 0.0f, z);
  zone.radius = radius;
  zone.innerRadius = inner;
  zone.height = 2.0f;
  zone.fromAngle = from;
  zone.toAngle = to;
  return zone;
}

} // namespace

TEST(PhTrackingZone, ABoxHoldsWhatIsInItTurnedAsItIs) {
  const PhTrackingZone box = boxAt(1.0f, 2.0f, 2.0f, 1.0f);
  EXPECT_TRUE(phZoneHolds(box, PhVector3f(1.9f, 1.0f, 2.4f)));
  EXPECT_FALSE(phZoneHolds(box, PhVector3f(2.1f, 1.0f, 2.0f)));
  EXPECT_FALSE(phZoneHolds(box, PhVector3f(1.0f, 2.5f, 2.0f))) << "above it";
  EXPECT_TRUE(phZoneHolds(box, PhVector3f(1.0f, 2.5f, 2.0f), false))
      << "on the plane alone";
  // Turned a quarter: its width now lies along z.
  const PhTrackingZone turned = boxAt(1.0f, 2.0f, 2.0f, 1.0f, 90.0f);
  EXPECT_TRUE(phZoneHolds(turned, PhVector3f(1.0f, 1.0f, 2.9f)));
  EXPECT_FALSE(phZoneHolds(turned, PhVector3f(1.9f, 1.0f, 2.0f)));
  // Its spot: across its width, then its depth.
  const PhVector2f spot = phZoneSpot(box, PhVector3f(1.5f, 0.0f, 2.25f));
  EXPECT_NEAR(spot.x(), 0.75f, 1e-5f);
  EXPECT_NEAR(spot.y(), 0.75f, 1e-5f);
  // Turned, +x of the plane is where its depth runs out: yaw takes its +z
  // towards +x.
  const PhVector2f turnedSpot =
      phZoneSpot(turned, PhVector3f(1.25f, 0.0f, 2.0f));
  EXPECT_NEAR(turnedSpot.x(), 0.5f, 1e-5f);
  EXPECT_NEAR(turnedSpot.y(), 0.75f, 1e-5f);
}

TEST(PhTrackingZone, ARingGoesRoundAPillar) {
  // A pillar 0.4 m across, people within a metre of it, on its +x half only
  // (round from 0 to 180 degrees: from +z through +x to -z).
  const PhTrackingZone ring = ringAt(0.0f, 0.0f, 1.2f, 0.25f, 0.0f, 180.0f);
  EXPECT_FALSE(phZoneHolds(ring, PhVector3f(0.1f, 1.0f, 0.0f)))
      << "the pillar itself";
  EXPECT_TRUE(phZoneHolds(ring, PhVector3f(0.8f, 1.0f, 0.0f)));
  EXPECT_FALSE(phZoneHolds(ring, PhVector3f(-0.8f, 1.0f, 0.0f)))
      << "round the other side";
  EXPECT_FALSE(phZoneHolds(ring, PhVector3f(1.5f, 1.0f, 0.0f)));
  // Round: +z is 0, +x a half of 180 degrees, -z all of it.
  EXPECT_NEAR(phZoneSpot(ring, PhVector3f(0.0f, 0.0f, 0.8f)).x(), 0.0f, 1e-4f);
  EXPECT_NEAR(phZoneSpot(ring, PhVector3f(0.8f, 0.0f, 0.0f)).x(), 0.5f, 1e-4f);
  EXPECT_NEAR(phZoneSpot(ring, PhVector3f(0.0f, 0.0f, -0.8f)).x(), 1.0f, 1e-4f);
  // Out: from the pillar to the edge.
  EXPECT_NEAR(phZoneSpot(ring, PhVector3f(0.725f, 0.0f, 0.0f)).y(), 0.5f,
              1e-4f);
  // All the way round, either end the same.
  const PhTrackingZone whole = ringAt(0.0f, 0.0f, 1.2f, 0.0f, 90.0f, 90.0f);
  EXPECT_TRUE(phZoneHolds(whole, PhVector3f(-0.8f, 1.0f, 0.0f)));
  EXPECT_NEAR(phZoneSpot(whole, PhVector3f(0.0f, 0.0f, -0.8f)).x(), 0.25f,
              1e-4f);
}

TEST(PhTrackingZone, ExcludedIsLeftOutAndIncludedIsAllThereIs) {
  PhTrackingZone in = boxAt(0.0f, 0.0f, 4.0f, 4.0f);
  PhTrackingZone out = boxAt(1.0f, 1.0f, 1.0f, 1.0f);
  out.use = PhZoneUse::Exclude;
  const std::vector<PhTrackingZone> zones{in, out};
  EXPECT_TRUE(phZonesKeep(zones, PhVector3f(-1.0f, 1.0f, -1.0f)));
  EXPECT_FALSE(phZonesKeep(zones, PhVector3f(1.0f, 1.0f, 1.0f)));
  EXPECT_FALSE(phZonesKeep(zones, PhVector3f(3.0f, 1.0f, 0.0f)));
  // Excluding alone leaves the rest.
  const std::vector<PhTrackingZone> only{out};
  EXPECT_TRUE(phZonesKeep(only, PhVector3f(3.0f, 1.0f, 0.0f)));
  EXPECT_TRUE(phZonesKeep({}, PhVector3f(3.0f, 1.0f, 0.0f)));
}

TEST(PhTrackingZone, DwellCountsOnlyWhileInOneZone) {
  PhTrackingZone a = boxAt(0.0f, 0.0f, 1.0f, 1.0f);
  a.number = 4;
  a.dwellTime = 1.0f;
  PhTrackingZone b = boxAt(3.0f, 0.0f, 1.0f, 1.0f);
  b.number = 5;
  const std::vector<PhTrackingZone> zones{a, b};
  PhZoneDwell dwell;
  std::vector<PhTrackedObject> objects(1);
  objects[0].id = 1;
  for (int i = 0; i < 9; ++i)
    dwell.update(objects, zones, 0.1f);
  EXPECT_EQ(objects[0].zone, 4);
  EXPECT_NEAR(objects[0].dwell, 0.8f, 1e-4f) << "the first step starts it";
  EXPECT_FALSE(objects[0].dwelling);
  dwell.update(objects, zones, 0.1f);
  dwell.update(objects, zones, 0.1f);
  EXPECT_TRUE(objects[0].dwelling);
  // Into the other zone: it starts again.
  objects[0].position = PhVector3f(3.0f, 0.0f, 0.0f);
  dwell.update(objects, zones, 0.1f);
  EXPECT_EQ(objects[0].zone, 5);
  EXPECT_FLOAT_EQ(objects[0].dwell, 0.0f);
  EXPECT_FALSE(objects[0].dwelling) << "the other has no dwell time";
  // Out of both.
  objects[0].position = PhVector3f(10.0f, 0.0f, 0.0f);
  dwell.update(objects, zones, 0.1f);
  EXPECT_EQ(objects[0].zone, 0);
}

TEST(PhObjectTrackerAsset, AZoneLeavesOutAndSaysWhereOneStands) {
  auto device = std::make_shared<FakeScanner>();
  // Two people; one stands where a door swings.
  const Room room{{{1.0f, 3.0f}, {-1.0f, 2.0f}}, {}};
  Scanning scanning(device, {}, [&] { return room; });
  auto door = std::make_shared<PhTrackingZoneResource>();
  door->setUse(PhZoneUse::Exclude);
  door->setPosition(PhVector3f(-1.0f, 0.0f, 2.0f));
  door->setSize(PhVector3f(1.0f, 2.0f, 1.0f));
  auto counter = std::make_shared<PhTrackingZoneResource>();
  counter->setNumber(3);
  counter->setPosition(PhVector3f(1.0f, 0.0f, 3.0f));
  counter->setSize(PhVector3f(1.5f, 2.0f, 1.5f));
  counter->setDwellTime(0.3f);
  PhObjectTrackerResource tracker;
  tracker.setSources({device});
  tracker.setZones({door, counter});
  tracker.enable();
  ASSERT_TRUE(waitFor([&] {
    const auto frame = objectsOf(tracker)->latest();
    return frame && frame->objects.size() == 1 && frame->objects[0].dwelling;
  })) << tracker.getStatus().message;
  const PhTrackedObject seen = objectsOf(tracker)->latest()->objects[0];
  EXPECT_EQ(seen.zone, 3);
  EXPECT_NEAR(seen.position.x(), 1.0f, 0.15f);
  EXPECT_GT(seen.dwell, 0.3f);
  // The middle of the counter's zone, give or take the side it is seen from.
  EXPECT_NEAR(seen.spot.x(), 0.5f, 0.1f);
  EXPECT_NEAR(seen.spot.y(), 0.5f, 0.15f);
  tracker.disable();
}

TEST(PhTrackingZoneAsset, ItsSettingsSurviveAnAsset) {
  PhTrackingZoneResource zone;
  zone.setNumber(7);
  zone.setShape(PhZoneShape::Cylinder);
  zone.setUse(PhZoneUse::Exclude);
  zone.setRadius(1.5f);
  zone.setInnerRadius(0.3f);
  zone.setFromAngle(-45.0f);
  zone.setToAngle(45.0f);
  zone.setDwellTime(2.0f);
  PhTrackingZoneResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(&zone, zone.getTypeInfo())));
  const PhTrackingZone back = loaded.getZone();
  EXPECT_EQ(back.number, 7);
  EXPECT_EQ(back.shape, PhZoneShape::Cylinder);
  EXPECT_EQ(back.use, PhZoneUse::Exclude);
  EXPECT_FLOAT_EQ(back.radius, 1.5f);
  EXPECT_FLOAT_EQ(back.innerRadius, 0.3f);
  EXPECT_FLOAT_EQ(back.fromAngle, -45.0f);
  EXPECT_FLOAT_EQ(back.toAngle, 45.0f);
  EXPECT_FLOAT_EQ(back.dwellTime, 2.0f);
}

TEST_F(PhObjectNodes, AnObjectSensorSaysWhoBeganToDwell) {
  PhObjectSensorNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(tracker));
  const auto send = [&](bool dwelling) {
    PhObjectFrame frame;
    frame.stamp.hostTimeNs = PhFrameStamp::now();
    PhTrackedObject object;
    object.id = 5;
    object.zone = 2;
    object.spot = PhVector2f(0.25f, 0.75f);
    object.dwell = dwelling ? 3.0f : 1.0f;
    object.dwelling = dwelling;
    frame.objects.push_back(object);
    objectsOf(*tracker)->publish(std::move(frame));
  };
  send(false);
  node.process(); // appeared
  const auto dwelled = node.findOutput("dwelled")->revision();
  send(true);
  node.process();
  EXPECT_NE(node.findOutput("dwelled")->revision(), dwelled);
  EXPECT_DOUBLE_EQ(node.findOutput("id")->value().toReal(), 5.0);
  EXPECT_DOUBLE_EQ(node.findOutput("zone")->value().toReal(), 2.0);
  const float *row =
      node.findOutput("objects")->value().getAs<PhTensor>()->floatData();
  EXPECT_FLOAT_EQ(row[9], 2.0f);
  EXPECT_FLOAT_EQ(row[10], 0.25f);
  EXPECT_FLOAT_EQ(row[11], 0.75f);
  EXPECT_FLOAT_EQ(row[12], 3.0f);
  EXPECT_FLOAT_EQ(row[13], 1.0f);
  // Still dwelling: not told again.
  const auto once = node.findOutput("dwelled")->revision();
  send(true);
  node.process();
  EXPECT_EQ(node.findOutput("dwelled")->revision(), once);
}

// ── Boxes from a picture ───────────────────────────────────────────────────

TEST(PhTrackObjectsNode, KeepsEachBoxsIdAsTheyCross) {
  PhTrackObjectsNode node;
  node.setAppearTime(0.0f);
  const auto boxes = [](float ax, float bx) {
    // Two 40-pixel boxes on a line, a above b by 10 pixels.
    const std::vector<float> rows{ax, 100.0f, 40.0f, 40.0f,
                                  bx, 110.0f, 40.0f, 40.0f};
    return PhVariant(PhTensor::fromFloats({2, 4}, rows.data()));
  };
  std::map<int, float> startedAt;
  for (int step = 0; step <= 40; ++step) {
    // a goes right and b left, 15 pixels a step each: they pass each other.
    node.findInput("boxes")->setValue(
        boxes(50.0f + 15.0f * step, 650.0f - 15.0f * step));
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    // A new thing counts once it is found a second time.
    if (step == 0)
      continue;
    const auto rows = node.findOutput("objects")->value().getAs<PhTensor>();
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->dim(0), 2);
    for (int i = 0; i < 2; ++i) {
      const float *r = rows->floatData() + i * rows->dim(1);
      const int id = static_cast<int>(r[0]);
      if (step == 1)
        startedAt[id] = r[1];
      // The one that started on the left is still the one going right.
      const bool fromLeft = startedAt.at(id) < 300.0f;
      EXPECT_EQ(r[3] >= 0.0f || step < 4, fromLeft || step < 4)
          << "step " << step << " id " << id;
      const float expected =
          fromLeft ? 70.0f + 15.0f * step : 670.0f - 15.0f * step;
      // Where it was found, give or take what the follower smooths.
      EXPECT_NEAR(r[1], expected, step < 4 ? 20.0f : 6.0f)
          << "step " << step << " id " << id;
    }
  }
  ASSERT_EQ(startedAt.size(), 2u);
  // As an Objects frame too, for Object OSC Send.
  const auto frame = node.findOutput("frame")->value().getAs<PhObjectFrame>();
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->objects.size(), 2u);
}

TEST(PhTrackObjectsNode, SaysWhoCameAndWent) {
  PhTrackObjectsNode node;
  node.setAppearTime(0.0f);
  node.setLostTime(0.05f);
  const std::vector<float> one{10.0f, 10.0f, 20.0f, 20.0f};
  const auto appeared = node.findOutput("appeared")->revision();
  for (int i = 0; i < 2; ++i) {
    node.findInput("boxes")->setValue(
        PhVariant(PhTensor::fromFloats({1, 4}, one.data())));
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_NE(node.findOutput("appeared")->revision(), appeared);
  const double id = node.findOutput("id")->value().toReal();
  const auto disappeared = node.findOutput("disappeared")->revision();
  for (int i = 0; i < 10; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    node.findInput("boxes")->setValue(PhVariant());
    node.process();
  }
  EXPECT_NE(node.findOutput("disappeared")->revision(), disappeared);
  EXPECT_DOUBLE_EQ(node.findOutput("id")->value().toReal(), id);
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 0.0);
}

// ── Made-up objects ────────────────────────────────────────────────────────

TEST(PhDummyObjects, WalkInTheAreaComeAndGoAndHoldWhereTheyAreTold) {
  PhDummyObjectsResource dummy;
  dummy.setWanderers(3);
  dummy.setSpeed(2.0f);
  dummy.setLifetime(0.3f);
  dummy.setAreaMin(PhVector2f(-1.0f, 0.0f));
  dummy.setAreaMax(PhVector2f(1.0f, 2.0f));
  dummy.setFixed({PhVector2f(0.5f, 1.5f)});
  dummy.setRate(60.0f);
  auto counter = std::make_shared<PhTrackingZoneResource>();
  counter->setNumber(9);
  counter->setPosition(PhVector3f(0.5f, 0.0f, 1.5f));
  counter->setSize(PhVector3f(0.2f, 2.0f, 0.2f));
  counter->setDwellTime(0.2f);
  dummy.setZones({counter});
  dummy.enable();
  auto sensor = dummy.find<PhObjectSensor>("Objects");
  ASSERT_TRUE(sensor);
  std::set<int> ids;
  ASSERT_TRUE(waitFor([&] {
    const auto frame = sensor->latest();
    if (!frame)
      return false;
    for (const PhTrackedObject &object : frame->objects) {
      ids.insert(object.id);
      // Never out of the area.
      EXPECT_GE(object.position.x(), -1.0f - 1e-4f);
      EXPECT_LE(object.position.x(), 1.0f + 1e-4f);
      EXPECT_GE(object.position.z(), -1e-4f);
      EXPECT_LE(object.position.z(), 2.0f + 1e-4f);
    }
    // The three first and some who came after them, and the held one.
    return ids.size() >= 7;
  }));
  EXPECT_TRUE(ids.contains(1));
  EXPECT_TRUE(dummy.isStreaming());
  // The held one is in the counter's zone and stays.
  ASSERT_TRUE(waitFor([&] {
    const auto frame = sensor->latest();
    return frame && std::ranges::any_of(frame->objects, [](const auto &o) {
             return o.id == 1 && o.zone == 9 && o.dwelling;
           });
  }));
  // Moved by hand: it goes there, with the same id.
  dummy.setFixed({PhVector2f(-0.5f, 0.5f)});
  ASSERT_TRUE(waitFor([&] {
    const auto frame = sensor->latest();
    return frame && std::ranges::any_of(frame->objects, [](const auto &o) {
             return o.id == 1 && std::abs(o.position.x() + 0.5f) < 1e-4f &&
                    o.zone == 0;
           });
  }));
  dummy.disable();
  EXPECT_FALSE(dummy.isStreaming());
}

TEST(PhDummyObjects, TheSameSeedWalksTheSameWay) {
  const auto firstPlaces = [](int seed) {
    PhDummyObjectsResource dummy;
    dummy.setWanderers(2);
    dummy.setSeed(seed);
    // One frame a second: the first stays long enough to be read.
    dummy.setRate(1.0f);
    dummy.enable();
    auto sensor = dummy.find<PhObjectSensor>("Objects");
    EXPECT_TRUE(waitFor([&] { return sensor->frameCount() > 0; }));
    // Where they start: before any time has passed to walk.
    const auto frame = sensor->latest();
    dummy.disable();
    std::vector<float> places;
    for (const auto &o : frame->objects)
      places.insert(places.end(), {o.position.x(), o.position.z()});
    return places;
  };
  EXPECT_EQ(firstPlaces(5), firstPlaces(5));
  EXPECT_NE(firstPlaces(5), firstPlaces(6));
}

// ── Painted by hand ────────────────────────────────────────────────────────

TEST(PhPaintMask, AStrokePaintsWhereItGoesAndIsKeptInThePicture) {
  PhPaintMaskResource mask;
  mask.setWidth(100);
  mask.setHeight(50);
  mask.fillBlack();
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.5f, 0.5f)), 0.0f);
  mask.setBrushSize(10.0f);
  mask.setBrushSoftness(0.0f);
  // Across the middle, left to right, not yet applied.
  const std::string painted =
      mask.paintedWith({PhVector2f(0.1f, 0.5f), PhVector2f(0.9f, 0.5f)}, false);
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.5f, 0.5f)), 0.0f)
      << "it only says what the picture would be";
  mask.setPicture(painted);
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.5f, 0.5f)), 1.0f);
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.5f, 0.1f)), 0.0f) << "above it";
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.97f, 0.5f)), 0.0f)
      << "past its end";
  // Black over the white: the eraser.
  mask.setPicture(mask.paintedWith({PhVector2f(0.5f, 0.5f)}, true));
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.5f, 0.5f)), 0.0f);
  EXPECT_FLOAT_EQ(mask.valueAt(PhVector2f(0.3f, 0.5f)), 1.0f);

  // The picture is what is saved, and it says its size.
  PhPaintMaskResource loaded;
  ASSERT_TRUE(PhReflectionArchive::load(
      &loaded, loaded.getTypeInfo(),
      PhReflectionArchive::save(&mask, mask.getTypeInfo())));
  EXPECT_EQ(loaded.getWidth(), 100);
  EXPECT_EQ(loaded.getHeight(), 50);
  EXPECT_FLOAT_EQ(loaded.valueAt(PhVector2f(0.3f, 0.5f)), 1.0f);
  const auto image = loaded.acquireImage();
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 100);
}

TEST(PhPaintMask, ASoftBrushFadesToItsEdge) {
  PhPaintMaskResource mask;
  mask.setWidth(64);
  mask.setHeight(64);
  mask.fillBlack();
  mask.setBrushSize(40.0f);
  mask.setBrushSoftness(1.0f);
  mask.setPicture(mask.paintedWith({PhVector2f(0.5f, 0.5f)}, false));
  const float middle = mask.valueAt(PhVector2f(0.5f, 0.5f));
  const float halfway = mask.valueAt(PhVector2f(0.5f + 10.0f / 64, 0.5f));
  const float edge = mask.valueAt(PhVector2f(0.5f + 19.0f / 64, 0.5f));
  EXPECT_GT(middle, 0.95f);
  EXPECT_GT(halfway, 0.3f);
  EXPECT_LT(halfway, 0.7f);
  EXPECT_LT(edge, 0.1f);
}

TEST(PhTrackingZone, APaintedZoneHoldsOnlyWhereItIsWhite) {
  // A 4 x 4 m box with only its near-left quarter painted: the picture's
  // bottom left is the zone's -x, -z corner.
  auto mask = std::make_shared<PhPaintMaskResource>();
  mask->setWidth(40);
  mask->setHeight(40);
  mask->fillBlack();
  mask->setBrushSize(16.0f);
  mask->setBrushSoftness(0.0f);
  mask->setPicture(mask->paintedWith({PhVector2f(0.25f, 0.75f)}, false));
  PhTrackingZoneResource zone;
  zone.setSize(PhVector3f(4.0f, 2.0f, 4.0f));
  zone.setMask(PhRef<PhPaintMaskResource>(mask));
  const PhTrackingZone painted = zone.getZone();
  ASSERT_TRUE(painted.mask);
  EXPECT_TRUE(phZoneHolds(painted, PhVector3f(-1.0f, 1.0f, -1.0f)));
  EXPECT_FALSE(phZoneHolds(painted, PhVector3f(1.0f, 1.0f, -1.0f)));
  EXPECT_FALSE(phZoneHolds(painted, PhVector3f(-1.0f, 1.0f, 1.0f)));
  // As it is painted now: more paint, more zone.
  mask->setPicture(mask->paintedWith({PhVector2f(0.75f, 0.25f)}, false));
  EXPECT_TRUE(phZoneHolds(zone.getZone(), PhVector3f(1.0f, 1.0f, 1.0f)));
}

namespace {

std::shared_ptr<PhObjectFrame> crowd(int64_t timeNs) {
  auto frame = std::make_shared<PhObjectFrame>();
  frame->stamp.hostTimeNs = timeNs;
  const auto add = [&](int id, float x, float z, float age, bool seen) {
    PhTrackedObject object;
    object.id = id;
    object.position = PhVector3f(x, 0.0f, z);
    object.velocity = PhVector3f(2.0f, 0.0f, -1.0f);
    object.width = 0.5f;
    object.depth = 1.0f;
    object.age = age;
    object.seen = seen;
    frame->objects.push_back(object);
  };
  add(1, 1.0f, 1.0f, 5.0f, true);  // in the area
  add(2, 3.0f, 2.0f, 0.1f, true);  // in it, just come
  add(3, 9.0f, 1.0f, 8.0f, true);  // outside
  add(4, 2.0f, 3.0f, 2.0f, false); // in it, hidden
  return frame;
}

std::vector<int> idsOf(const PhObjectsFilterNode &node) {
  std::vector<int> ids;
  if (const auto frame =
          node.findOutput("frame")->value().getAs<PhObjectFrame>())
    for (const PhTrackedObject &object : frame->objects)
      ids.push_back(object.id);
  return ids;
}

} // namespace

TEST(PhObjectsFilterNode, KeepsWhatIsInTheAreaOldEnoughAndSeen) {
  PhObjectsFilterNode node;
  node.onStart();
  node.findInput("frame")->setValue(PhVariant(crowd(1)));
  node.process();
  EXPECT_EQ(idsOf(node), (std::vector<int>{1, 2, 3, 4})); // as it came

  node.setUseArea(true);
  node.setAreaMin(PhVector2f(0.0f, 0.0f));
  node.setAreaMax(PhVector2f(4.0f, 4.0f));
  node.process();
  EXPECT_EQ(idsOf(node), (std::vector<int>{1, 2, 4}));
  node.setMinAge(0.5f);
  node.process();
  EXPECT_EQ(idsOf(node), (std::vector<int>{1, 4}));
  node.setOnlySeen(true);
  node.process();
  EXPECT_EQ(idsOf(node), (std::vector<int>{1}));
  EXPECT_EQ(node.findOutput("count")->value().toDouble(), 1.0);
}

TEST(PhObjectsFilterNode, TheOldestWhenThereAreTooMany) {
  PhObjectsFilterNode node;
  node.setMaxObjects(2);
  node.onStart();
  node.findInput("frame")->setValue(PhVariant(crowd(1)));
  node.process();
  EXPECT_EQ(idsOf(node), (std::vector<int>{3, 1}));
}

TEST(PhObjectsFilterNode, NormalisesToTheArea) {
  PhObjectsFilterNode node;
  node.setUseArea(true);
  node.setNormalized(true);
  node.setAreaMin(PhVector2f(4.0f, 0.0f)); // corners either way round
  node.setAreaMax(PhVector2f(0.0f, 8.0f));
  node.onStart();
  node.findInput("frame")->setValue(PhVariant(crowd(1)));
  node.process();
  const auto frame = node.findOutput("frame")->value().getAs<PhObjectFrame>();
  ASSERT_TRUE(frame);
  ASSERT_EQ(frame->objects.size(), 3u);
  const PhTrackedObject &first = frame->objects[0];
  EXPECT_FLOAT_EQ(first.position.x(), 0.25f);
  EXPECT_FLOAT_EQ(first.position.z(), 0.125f);
  EXPECT_FLOAT_EQ(first.velocity.x(), 0.5f);
  EXPECT_FLOAT_EQ(first.velocity.z(), -0.125f);
  EXPECT_FLOAT_EQ(first.width, 0.125f);
  EXPECT_FLOAT_EQ(first.depth, 0.125f);
}

TEST(PhObjectsFilterNode, ZonesSayWhereAndForHowLong) {
  // A counter at x 0..2 holds; a door at x 2.5..3.5 is left out.
  auto counter = std::make_shared<PhTrackingZoneResource>();
  counter->setNumber(7);
  counter->setPosition(PhVector3f(1.0f, 0.0f, 1.0f));
  counter->setSize(PhVector3f(2.0f, 2.0f, 2.0f));
  counter->setDwellTime(1.0f);
  auto door = std::make_shared<PhTrackingZoneResource>();
  door->setUse(PhZoneUse::Exclude);
  door->setPosition(PhVector3f(3.0f, 0.0f, 2.0f));
  door->setSize(PhVector3f(1.0f, 2.0f, 4.0f));
  PhObjectsFilterNode node;
  node.setZones({counter, door});
  node.onStart();
  int64_t now = 1'000'000'000;
  for (int step = 0; step < 4; ++step) {
    node.findInput("frame")->setValue(PhVariant(crowd(now)));
    node.process();
    now += 400'000'000;
  }
  const auto frame = node.findOutput("frame")->value().getAs<PhObjectFrame>();
  ASSERT_TRUE(frame);
  // Only the one at the counter: 2 and 3 are in no Include zone, 4 neither.
  ASSERT_EQ(frame->objects.size(), 1u);
  EXPECT_EQ(frame->objects[0].id, 1);
  EXPECT_EQ(frame->objects[0].zone, 7);
  EXPECT_NEAR(frame->objects[0].dwell, 1.2f, 1e-4f);
  EXPECT_TRUE(frame->objects[0].dwelling);
}
