#include "PhObjectTracking.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhGraphPort.hpp"
#include "PhGraphScene.hpp"
#include "PhImage.hpp"
#include "PhObjectOscSendNode.hpp"
#include "PhObjectSensorNode.hpp"
#include "PhObjectTrackerResource.hpp"
#include "PhOneEuroFilter.hpp"
#include "PhOneEuroNode.hpp"
#include "PhOsc.hpp"
#include "PhReflectionArchive.hpp"
#include "PhTensor.hpp"
#include "PhUdpSocket.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <gtest/gtest.h>
#include <map>
#include <numbers>
#include <random>
#include <thread>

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

class FakeScanner final : public PhDeviceResource {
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
      << tracker.getStatus();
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
    return tracker.getStatus().find("2 of 2") != std::string::npos;
  })) << tracker.getStatus();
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
      << tracker.getStatus();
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
      << tracker.getStatus();

  tracker.learnBackground();
  EXPECT_TRUE(tracker.isLearning());
  ASSERT_TRUE(waitFor([&] { return !tracker.isLearning(); }))
      << tracker.getStatus();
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
      << tracker.getStatus();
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
      << tracker.getStatus();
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
      << tracker.getStatus();
  scanning.reset();
  // The last scan stands in for what is there until it is a second old.
  EXPECT_TRUE(waitFor([&] { return objectCount(tracker) == 0; }));
  EXPECT_TRUE(waitFor([&] { return !tracker.isStreaming(); }));
  EXPECT_TRUE(waitFor([&] {
    return tracker.getStatus().find("No scanner") != std::string::npos;
  })) << tracker.getStatus();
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
  node.setDevice(PhRef<PhDeviceResource>(tracker));
  publish({7, 9});
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 2.0);
  const auto rows = node.findOutput("objects")->value().getAs<PhTensor>();
  ASSERT_TRUE(rows);
  EXPECT_EQ(rows->shape(), (std::vector<int64_t>{2, 9}));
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
  EXPECT_FLOAT_EQ(values[9], 9.0f);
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
