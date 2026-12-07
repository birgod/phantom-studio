#include "kinematics/PhLegOdometry.hpp"

#include <array>
#include <cmath>
#include <numbers>

#include <gtest/gtest.h>

namespace {

constexpr double kG = 9.81;
constexpr double kDt = 0.01;

// A quadruped's feet under its hips, standing 0.18 m below the body.
const std::array<PhVector3d, 4> kStance = {
    PhVector3d(0.12, 0.08, -0.18), PhVector3d(0.12, -0.08, -0.18),
    PhVector3d(-0.12, 0.08, -0.18), PhVector3d(-0.12, -0.08, -0.18)};

void still(PhLegOdometry &odometry, double gyroZ = 0.0) {
  odometry.addImu(PhVector3d(0.0, 0.0, gyroZ), PhVector3d(0.0, 0.0, kG), kDt);
}

// The feet as the body sees them, when it stands at `at` turned `yaw` about
// the vertical and they stand at `world`.
std::vector<PhVector3d> seen(const std::array<PhVector3d, 4> &world,
                             const PhVector3d &at, double yaw) {
  const PhQuaterniond back(PhVector3d(0.0, 0.0, 1.0), -yaw);
  std::vector<PhVector3d> feet;
  for (const auto &foot : world)
    feet.push_back(back * PhVector3d(foot - at));
  return feet;
}

} // namespace

TEST(PhLegOdometry, NothingMovesBeforeTheImu) {
  PhLegOdometry odometry;
  odometry.addFeet({kStance.begin(), kStance.end()}, kDt);
  EXPECT_FALSE(odometry.valid());
  EXPECT_EQ(odometry.stance(), 0);
}

TEST(PhLegOdometry, StandingStillStaysPut) {
  PhLegOdometry odometry;
  for (int i = 0; i < 200; ++i) {
    still(odometry);
    odometry.addFeet({kStance.begin(), kStance.end()}, kDt);
  }
  EXPECT_EQ(odometry.stance(), 4);
  EXPECT_NEAR(odometry.position().norm(), 0.0, 1e-9);
  EXPECT_NEAR(odometry.yaw(), 0.0, 1e-9);
}

// A trot: the diagonal pairs take turns. The standing pair stays where it is
// on the ground; the swinging pair is lifted on a half sine, 20 mm at the top,
// and carried forward to land ahead of its hip -- close to the ground at
// lift-off and touch-down, where only its motion tells it is not standing.
TEST(PhLegOdometry, TrottingForwardIsCountedByTheStandingFeet) {
  PhLegOdometry odometry;
  constexpr double kSpeed = 0.2, kHalf = 0.3, kLift = 0.02; // m/s, s, m
  std::array<PhVector3d, 4> world = kStance, liftOff = kStance;
  PhVector3d body = PhVector3d::Zero();
  int pair = -1;
  for (int i = 0; i < int(2.0 / kDt); ++i) {
    const double t = i * kDt;
    body = PhVector3d(kSpeed * t, 0.0, 0.0);
    const int now = int(t / kHalf) % 2; // 0: FL + RR stand
    const double phase = std::fmod(t, kHalf) / kHalf;
    for (int leg = 0; leg < 4; ++leg) {
      const bool swings = (leg == 0 || leg == 3) != (now == 0);
      if (!swings) {
        world[leg].z() = kStance[leg].z(); // put down where it swung to
        continue;
      }
      if (now != pair)
        liftOff[leg] = world[leg];
      const double landAt = kSpeed * (t - phase * kHalf + kHalf) +
                            kStance[leg].x() + kSpeed * kHalf / 2;
      world[leg].x() = liftOff[leg].x() + phase * (landAt - liftOff[leg].x());
      world[leg].z() =
          kStance[leg].z() + kLift * std::sin(std::numbers::pi * phase);
    }
    pair = now;
    still(odometry);
    odometry.addFeet(seen(world, body, 0.0), kDt);
  }
  EXPECT_NEAR(odometry.position().x(), body.x(), 0.01);
  EXPECT_NEAR(odometry.position().y(), 0.0, 1e-6);
}

// A swinging foot low over the ground moves on; one that stays with the
// standing feet stands.
TEST(PhLegOdometry, AFootMovingPastTheGroundIsNotStanding) {
  PhLegOdometry odometry;
  std::array<PhVector3d, 4> feet = kStance;
  still(odometry);
  odometry.addFeet({feet.begin(), feet.end()}, kDt);
  feet[1].x() += 0.005; // 0.5 m/s forward, 5 mm up: swinging
  feet[1].z() += 0.005;
  still(odometry);
  odometry.addFeet({feet.begin(), feet.end()}, kDt);
  EXPECT_EQ(odometry.stance(), 3);
  EXPECT_NEAR(odometry.position().norm(), 0.0, 1e-9);
}

// Feet of 9 mm radius rolling forward as the body walks over them: their
// centres move forward over the ground by the radius times the turn.
TEST(PhLegOdometry, ARoundFootRollsUnderTheBody) {
  PhLegOdometry odometry;
  odometry.footRadius = 0.009;
  constexpr double kRoll = 0.5; // rad/s about y: rolling forward
  for (int i = 0; i < 100; ++i) {
    const double angle = kRoll * i * kDt;
    const PhVector3d body(0.1 * i * kDt, 0.0, 0.0); // 0.1 m/s
    const PhVector3d rolled(odometry.footRadius * angle, 0.0, 0.0);
    std::vector<PhVector3d> feet;
    for (const auto &foot : kStance)
      feet.push_back(foot + rolled - body);
    const std::vector<PhQuaterniond> turns(
        4, PhQuaterniond(PhVector3d(0.0, 1.0, 0.0), angle));
    still(odometry);
    odometry.addFeet(feet, kDt, turns);
  }
  EXPECT_NEAR(odometry.position().x(), 0.1 * 99 * kDt, 1e-5);
}

TEST(PhLegOdometry, TurningOnTheSpotTurnsTheHeadingNotThePlace) {
  PhLegOdometry odometry;
  still(odometry); // the attitude is set before it turns
  constexpr double kRate = 0.5;
  double yaw = 0.0;
  for (int i = 0; i < int(2.0 / kDt); ++i) {
    still(odometry, kRate);
    yaw += kRate * kDt;
    odometry.addFeet(seen(kStance, PhVector3d::Zero(), yaw), kDt);
  }
  EXPECT_NEAR(odometry.yaw(), 1.0, 1e-3);
  EXPECT_NEAR(odometry.position().norm(), 0.0, 1e-3);
}
