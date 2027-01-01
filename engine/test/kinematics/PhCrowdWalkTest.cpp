#include <kinematics/PhCrowdWalk.hpp>
#include <kinematics/PhWalkGround.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A crowd on the ground: the way round what is in the way, and round each
// other.
namespace {

using Triangle = PhWalkGround::Triangle;

// A box from one corner to the other.
void addBox(std::vector<Triangle> &to, const PhVector3f &low,
            const PhVector3f &high) {
  const auto corner = [&](int i) {
    return PhVector3f(i & 1 ? high.x() : low.x(), i & 2 ? high.y() : low.y(),
                      i & 4 ? high.z() : low.z());
  };
  static constexpr int kSides[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6},
                                       {0, 1, 5, 4}, {2, 3, 7, 6},
                                       {0, 2, 6, 4}, {1, 3, 7, 5}};
  for (const auto &side : kSides) {
    to.push_back({corner(side[0]), corner(side[1]), corner(side[2])});
    to.push_back({corner(side[0]), corner(side[2]), corner(side[3])});
  }
}

void addQuad(std::vector<Triangle> &to, const PhVector3f &a,
             const PhVector3f &b, const PhVector3f &c, const PhVector3f &d) {
  to.push_back({a, b, c});
  to.push_back({a, c, d});
}

PhWalkGround openGround(std::vector<Triangle> obstacles = {}) {
  return PhWalkGround({}, obstacles, {-10.0f, 0.5f, -10.0f},
                      {10.0f, 0.5f, 10.0f}, {});
}

// How near any two of them are, less what they are wide.
float nearest(const std::vector<PhWalker> &walkers) {
  float least = 1e9f;
  for (size_t i = 0; i < walkers.size(); ++i)
    for (size_t j = 0; j < i; ++j)
      least = std::min(least, (walkers[i].at - walkers[j].at).norm() -
                                  walkers[i].radius - walkers[j].radius);
  return least;
}

} // namespace

TEST(PhCrowdWalkTest, OnOpenGroundTheWayIsStraight) {
  const PhWalkGround ground = openGround();
  EXPECT_FLOAT_EQ(ground.heightAt(3.0f, 2.0f), 0.5f);
  const auto way = ground.wayTo({6.0f, 2.0f});
  for (const PhVector2f at : {PhVector2f(-8.0f, -7.0f), PhVector2f(5.0f, -9.0f),
                              PhVector2f(-3.3f, 8.1f)}) {
    const PhVector2f straight = way->goal() - at;
    EXPECT_NEAR(way->distance(at), straight.norm(), straight.norm() * 0.05f);
    EXPECT_GT(way->from(at).dot(straight) / straight.norm(), 0.99f);
  }
}

TEST(PhCrowdWalkTest, GoesRoundAWallAndNotThroughIt) {
  std::vector<Triangle> wall;
  addBox(wall, {-1.0f, 0.0f, -8.0f}, {-0.8f, 3.0f, 20.0f});
  const PhWalkGround ground = openGround(wall);
  EXPECT_FALSE(ground.isFree({-0.9f, 0.0f}));
  EXPECT_TRUE(ground.isFree({-2.5f, 0.0f}));
  const auto way = ground.wayTo({5.0f, 5.0f});
  // By the open end, at -8.
  EXPECT_GT(way->distance({-5.0f, 5.0f}), 24.0f);
  EXPECT_LT(way->from({-4.0f, 5.0f}).y(), -0.5f);

  std::vector<PhWalker> walkers(1);
  walkers[0].at = {-5.0f, 5.0f};
  walkers[0].way = way.get();
  walkers[0].arrive = 0.5f;
  for (int i = 0; i < 1500 && !walkers[0].isThere; ++i) {
    phWalkCrowd(walkers, {}, ground, {}, 1.0f / 30.0f);
    ASSERT_TRUE(ground.isFree(walkers[0].at)) << i;
  }
  EXPECT_TRUE(walkers[0].isThere);
  // A beam one goes under, and a kerb one steps on, are not in the way.
  std::vector<Triangle> beam;
  addBox(beam, {-1.0f, 2.6f, -20.0f}, {-0.8f, 3.0f, 20.0f});
  addBox(beam, {1.0f, 0.0f, -20.0f}, {1.2f, 0.7f, 20.0f});
  const PhWalkGround under = openGround(beam);
  EXPECT_LT(under.wayTo({5.0f, 5.0f})->distance({-5.0f, 5.0f}), 10.6f);
}

TEST(PhCrowdWalkTest, AFloorEndsAndIsAsHighAsItIs) {
  std::vector<Triangle> floor;
  // Flat, a ramp up, flat above; and a ledge down from there to the side.
  addQuad(floor, {0, 0, 0}, {0, 0, 4}, {10, 0, 4}, {10, 0, 0});
  addQuad(floor, {10, 0, 0}, {10, 0, 4}, {20, 4, 4}, {20, 4, 0});
  addQuad(floor, {20, 4, 0}, {20, 4, 4}, {30, 4, 4}, {30, 4, 0});
  addQuad(floor, {20, 0, 4}, {20, 0, 10}, {30, 0, 10}, {30, 0, 4});
  const PhWalkGround ground(floor, {}, {0, 0, 0}, {0, 0, 0}, {});
  EXPECT_NEAR(ground.heightAt(5.0f, 2.0f), 0.0f, 1e-3f);
  EXPECT_NEAR(ground.heightAt(15.0f, 2.0f), 2.0f, 0.02f);
  EXPECT_NEAR(ground.heightAt(25.0f, 2.0f), 4.0f, 1e-3f);
  EXPECT_FALSE(ground.isFree({5.0f, 7.0f}));
  EXPECT_FALSE(ground.isFree({5.0f, 0.1f}));
  const auto up = ground.wayTo({25.0f, 2.0f});
  EXPECT_TRUE(std::isfinite(up->distance({2.0f, 2.0f})));
  // Nobody jumps down.
  EXPECT_FALSE(std::isfinite(up->distance({25.0f, 8.0f})));
  const auto free = ground.nearestFree({5.0f, 9.0f});
  ASSERT_TRUE(free);
  EXPECT_TRUE(ground.isFree(*free));
  EXPECT_NEAR(free->y(), 3.5f, 0.5f);

  // Too steep to walk up.
  std::vector<Triangle> cliff;
  addQuad(cliff, {0, 0, 0}, {0, 0, 4}, {10, 0, 4}, {10, 0, 0});
  addQuad(cliff, {10, 0, 0}, {10, 0, 4}, {13, 6, 4}, {13, 6, 0});
  const PhWalkGround steep(cliff, {}, {0, 0, 0}, {0, 0, 0}, {});
  EXPECT_TRUE(steep.isFree({5.0f, 2.0f}));
  EXPECT_FALSE(steep.isFree({11.5f, 2.0f}));
}

TEST(PhCrowdWalkTest, TwoCrowdsGoThroughEachOther) {
  const PhWalkGround ground = openGround();
  const auto right = ground.wayTo({12.0f, 0.0f});
  const auto left = ground.wayTo({-12.0f, 0.0f});
  std::vector<PhWalker> walkers;
  for (int side = 0; side < 2; ++side)
    for (int i = 0; i < 40; ++i) {
      PhWalker walker;
      walker.at = {(side ? 5.0f : -5.0f) + 0.8f * float(i % 5),
                   -3.0f + 0.8f * float(i / 5)};
      walker.way = side ? left.get() : right.get();
      walker.speed = 1.2f + 0.01f * float(i);
      walker.arrive = 0.0f;
      walkers.push_back(walker);
    }
  float least = 1e9f;
  int crossed = 0;
  for (int i = 0; i < 900; ++i) {
    phWalkCrowd(walkers, {}, ground, {}, 1.0f / 30.0f);
    least = std::min(least, nearest(walkers));
    crossed = 0;
    for (size_t k = 0; k < walkers.size(); ++k)
      crossed += (k < 40 ? walkers[k].at.x() : -walkers[k].at.x()) > 6.0f;
    if (crossed == 80)
      break;
  }
  EXPECT_EQ(crossed, 80);
  EXPECT_GT(least, -0.15f); // shoulder to shoulder at most
}

TEST(PhCrowdWalkTest, TheyMakeRoomForAStranger) {
  const PhWalkGround ground = openGround();
  std::vector<PhWalker> walkers(25);
  for (int i = 0; i < 25; ++i) {
    walkers[i].at = {-1.6f + 0.8f * float(i % 5), -1.6f + 0.8f * float(i / 5)};
    walkers[i].isThere = true;
  }
  PhCrowdStranger stranger{{-8.0f, 0.1f}, {1.5f, 0.0f}, 1.0f};
  float least = 1e9f;
  for (int i = 0; i < 300; ++i) {
    stranger.at += stranger.velocity / 30.0f;
    phWalkCrowd(walkers, {&stranger, 1}, ground, {}, 1.0f / 30.0f);
    for (const PhWalker &each : walkers)
      least = std::min(least, (each.at - stranger.at).norm());
  }
  EXPECT_GT(least, 1.0f);
  EXPECT_GT(nearest(walkers), -0.1f);
}

TEST(PhCrowdWalkTest, IsTheSameEveryTime) {
  const PhWalkGround ground = openGround();
  const auto way = ground.wayTo({0.0f, 0.0f});
  const auto run = [&] {
    std::vector<PhWalker> walkers(2000);
    for (size_t i = 0; i < walkers.size(); ++i) {
      walkers[i].at = {-9.0f + 0.4f * float(i % 45),
                       -9.0f + 0.4f * float(i / 45)};
      walkers[i].way = way.get();
    }
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 60; ++i)
      phWalkCrowd(walkers, {}, ground, {}, 1.0f / 30.0f);
    std::cout << "2000: "
              << std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - start)
                         .count() /
                     60.0
              << " ms a step\n";
    return walkers;
  };
  const auto a = run(), b = run();
  for (size_t i = 0; i < a.size(); ++i) {
    ASSERT_EQ(a[i].at, b[i].at);
    ASSERT_TRUE(ground.isFree(a[i].at));
  }
}
