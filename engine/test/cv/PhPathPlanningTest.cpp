#include <cv/PhPathPlanning.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A 5 x 5 m floor of 5 cm cells about the origin, free but for the boxes
// marked (x0, x1, z0, z1).
PhOccupancyGridFrame floorWith(std::vector<std::array<float, 4>> marked,
                               int8_t value = 100) {
  PhOccupancyGridFrame grid;
  grid.width = grid.height = 100;
  grid.cellSize = 0.05f;
  grid.originX = grid.originZ = -2.5f;
  grid.cells.assign(100 * 100, 0);
  for (const auto &[x0, x1, z0, z1] : marked)
    for (int j = 0; j < grid.height; ++j)
      for (int i = 0; i < grid.width; ++i) {
        const float x = grid.originX + (i + 0.5f) * grid.cellSize;
        const float z = grid.originZ + (j + 0.5f) * grid.cellSize;
        if (x > x0 && x < x1 && z > z0 && z < z1)
          grid.cells[j * grid.width + i] = value;
      }
  return grid;
}

// The least distance from the path's lines to the box (x0, x1, z0, z1).
float closestTo(const PhPath &path, const std::array<float, 4> &box) {
  const auto &[x0, x1, z0, z1] = box;
  float least = 1e9f;
  for (size_t k = 0; k + 1 < path.points.size(); ++k)
    for (int s = 0; s <= 100; ++s) {
      const PhVector2f p =
          path.points[k] + (path.points[k + 1] - path.points[k]) * (s / 100.0f);
      const float dx = std::max({x0 - p.x(), 0.0f, p.x() - x1});
      const float dz = std::max({z0 - p.y(), 0.0f, p.y() - z1});
      least = std::min(least, std::hypot(dx, dz));
    }
  return least;
}

float cellAt(const std::vector<float> &distance,
             const PhOccupancyGridFrame &grid, float x, float z) {
  const int i = static_cast<int>((x - grid.originX) / grid.cellSize);
  const int j = static_cast<int>((z - grid.originZ) / grid.cellSize);
  return distance[j * grid.width + i];
}

} // namespace

// From a cell's centre to the edge of the nearest cell in the way.
TEST(PhPathPlanning, HowFarEachCellIsFromWhatIsInTheWay) {
  const auto grid = floorWith({{0.0f, 0.05f, 0.0f, 0.05f}});
  const auto distance = phObstacleDistance(grid, 1.0f);
  ASSERT_EQ(distance.size(), grid.cells.size());
  EXPECT_FLOAT_EQ(cellAt(distance, grid, 0.02f, 0.02f), 0.0f);
  EXPECT_NEAR(cellAt(distance, grid, 0.52f, 0.02f), 0.475f, 1e-4f);
  EXPECT_NEAR(cellAt(distance, grid, 0.32f, 0.42f), 0.475f, 1e-4f);
  EXPECT_FLOAT_EQ(cellAt(distance, grid, -2.0f, -2.0f), 1.0f); // capped

  const auto unknown = floorWith({{0.0f, 0.05f, 0.0f, 0.05f}}, -1);
  EXPECT_FLOAT_EQ(
      cellAt(phObstacleDistance(unknown, 1.0f), unknown, 0.52f, 0.02f), 1.0f);
  EXPECT_NEAR(
      cellAt(phObstacleDistance(unknown, 1.0f, true), unknown, 0.52f, 0.02f),
      0.475f, 1e-4f);
}

// Nothing in the way: straight there.
TEST(PhPathPlanning, StraightThereWhenNothingIsInTheWay) {
  const PhPath path =
      phPlanPath(floorWith({}), {0.0f, 0.0f}, {0.3f, 2.0f}, PhPathOptions{});
  ASSERT_EQ(path.result, PhPathResult::Found);
  ASSERT_EQ(path.points.size(), 2u);
  EXPECT_NEAR(path.length, std::hypot(0.3f, 2.0f), 1e-4f);
}

// A wall 1.2 m wide a metre ahead: round it, never nearer than the radius,
// and not much longer than the shortest way round.
TEST(PhPathPlanning, RoundAWallKeepingClearOfIt) {
  const std::array<float, 4> wall = {-0.6f, 0.6f, 0.95f, 1.05f};
  PhPathOptions options;
  options.radius = 0.25f;
  const PhPath path =
      phPlanPath(floorWith({wall}), {0.0f, 0.0f}, {0.0f, 2.0f}, options);
  ASSERT_EQ(path.result, PhPathResult::Found);
  EXPECT_GE(path.points.size(), 3u);
  EXPECT_GE(closestTo(path, wall), options.radius - 0.03f);
  const float shortest = 2.0f * std::hypot(0.6f + options.radius, 1.0f);
  EXPECT_GT(path.length, shortest - 0.05f);
  EXPECT_LT(path.length, shortest + 0.6f);
}

// A gap of 80 cm in a wall: through it, down its middle.
TEST(PhPathPlanning, ThroughAGapDownItsMiddle) {
  const std::array<float, 4> left = {-2.5f, -0.4f, 0.95f, 1.05f};
  const std::array<float, 4> right = {0.4f, 2.5f, 0.95f, 1.05f};
  const PhPath path = phPlanPath(floorWith({left, right}), {-1.0f, 0.0f},
                                 {1.0f, 2.0f}, PhPathOptions{});
  ASSERT_EQ(path.result, PhPathResult::Found);
  EXPECT_GE(closestTo(path, left), 0.3f);
  EXPECT_GE(closestTo(path, right), 0.3f);

  PhPathOptions wide;
  wide.radius = 0.45f; // too wide for the gap
  EXPECT_EQ(
      phPlanPath(floorWith({left, right}), {-1.0f, 0.0f}, {1.0f, 2.0f}, wide)
          .result,
      PhPathResult::NoPath);
}

// A goal on a box (a person to follow stands on their own cells) moves to
// the nearest free floor; one deep inside something big cannot.
TEST(PhPathPlanning, AGoalInTheWayMovesOutOfIt) {
  const std::array<float, 4> box = {-0.15f, 0.15f, 1.85f, 2.3f};
  PhPathOptions options;
  options.radius = 0.25f;
  options.goalReach = 0.6f;
  const PhPath path =
      phPlanPath(floorWith({box}), {0.0f, 0.0f}, {0.0f, 1.95f}, options);
  ASSERT_EQ(path.result, PhPathResult::Found);
  EXPECT_NEAR(path.goal.x(), 0.0f, 0.06f);
  EXPECT_NEAR(path.goal.y(), 1.85f - 0.25f, 0.06f); // in front of it
  EXPECT_LT(closestTo(path, box), 0.32f);

  const std::array<float, 4> big = {-1.0f, 1.0f, 1.0f, 2.4f};
  EXPECT_EQ(
      phPlanPath(floorWith({big}), {0.0f, 0.0f}, {0.0f, 1.8f}, options).result,
      PhPathResult::GoalBlocked);
}

// Pressed up to a wall, nearer than the radius, it may still leave.
TEST(PhPathPlanning, ARobotTooCloseToSomethingMayLeave) {
  const std::array<float, 4> wall = {-2.5f, 2.5f, 0.15f, 0.25f};
  const PhPath path =
      phPlanPath(floorWith({wall}), {0.0f, 0.0f}, {1.0f, -1.5f}, {});
  ASSERT_EQ(path.result, PhPathResult::Found);
  EXPECT_GE(closestTo(path, wall), 0.14f);
}

// Unseen floor costs more, or blocks.
TEST(PhPathPlanning, UnseenFloorCostsMoreOrBlocks) {
  // The straight way crosses an unseen strip; a free way round is longer.
  const auto grid = floorWith({{-1.0f, 2.5f, 0.9f, 1.1f}}, -1);
  PhPathOptions options;
  options.unknownBlocks = true;
  const PhPath round = phPlanPath(grid, {0.0f, 0.0f}, {0.0f, 2.0f}, options);
  ASSERT_EQ(round.result, PhPathResult::Found);
  float leftmost = 0.0f;
  for (const PhVector2f &p : round.points)
    leftmost = std::min(leftmost, p.x());
  EXPECT_LT(leftmost, -1.2f); // round the strip's free end
  options.unknownBlocks = false;
  options.unknownCost = 1.0f;
  const PhPath across = phPlanPath(grid, {0.0f, 0.0f}, {0.0f, 2.0f}, options);
  ASSERT_EQ(across.result, PhPathResult::Found);
  EXPECT_NEAR(across.length, 2.0f, 1e-3f);
}

// Facing along the way it walks at full speed; facing away it turns on the
// spot, the short way; at the goal it stops.
TEST(PhPathPlanning, FollowingThePath) {
  const std::vector<PhVector2f> path = {{0.0f, 0.0f}, {0.0f, 2.0f}};
  PhFollowOptions options;
  const PhWalkCommand ahead =
      phFollowPath(path, {0.0f, 0.0f}, {0.0f, 1.0f}, options);
  EXPECT_FLOAT_EQ(ahead.forward, options.speed);
  EXPECT_FLOAT_EQ(ahead.yaw, 0.0f);
  EXPECT_NEAR(ahead.remaining, 2.0f, 1e-5f);
  EXPECT_FALSE(ahead.arrived);

  // Facing +x, the way (+z) is on its left: turn left, on the spot.
  const PhWalkCommand facingRight =
      phFollowPath(path, {0.0f, 0.0f}, {1.0f, 0.0f}, options);
  EXPECT_FLOAT_EQ(facingRight.forward, 0.0f);
  EXPECT_FLOAT_EQ(facingRight.yaw, options.yawRate);
  const PhWalkCommand facingLeft =
      phFollowPath(path, {0.0f, 0.0f}, {-1.0f, 0.0f}, options);
  EXPECT_FLOAT_EQ(facingLeft.yaw, -options.yawRate);

  // A little to the right of the way, facing along it: turns back left,
  // walking.
  const PhWalkCommand off =
      phFollowPath(path, {0.1f, 1.0f}, {0.0f, 1.0f}, options);
  EXPECT_GT(off.yaw, 0.0f);
  EXPECT_GT(off.forward, 0.2f);
  EXPECT_NEAR(off.offPath, 0.1f, 1e-5f);

  // Near the end it slows, never below the slowest gait; there it stops.
  const PhWalkCommand near =
      phFollowPath(path, {0.0f, 1.8f}, {0.0f, 1.0f}, options);
  EXPECT_LT(near.forward, options.speed);
  EXPECT_GE(near.forward, options.minSpeed);
  const PhWalkCommand there =
      phFollowPath(path, {0.0f, 1.95f}, {0.0f, 1.0f}, options);
  EXPECT_TRUE(there.arrived);
  EXPECT_FLOAT_EQ(there.forward, 0.0f);
  EXPECT_FLOAT_EQ(there.yaw, 0.0f);

  // Sideways towards the way, when asked.
  options.sideGain = 1.0f;
  const PhWalkCommand side =
      phFollowPath(path, {0.1f, 1.0f}, {0.0f, 1.0f}, options);
  EXPECT_NEAR(side.left, 0.1f, 1e-5f); // the way is on its left
}

// Facing someone off to the right as it walks a way straight ahead: it turns
// right, no further than faceOffset off the way, and walks the way forward
// and to its left, sideways no faster than sideSpeed.
TEST(PhPathPlanning, FacingAPointAsItWalks) {
  const std::vector<PhVector2f> path = {{0.0f, 0.0f}, {0.0f, 2.0f}};
  PhFollowOptions options;
  options.face = true;
  options.faceAt = PhVector2f(2.0f, 1.0f); // ahead and right: +x is right
  options.faceOffset = 0.8f;
  options.sideSpeed = 0.15f;
  const PhWalkCommand start =
      phFollowPath(path, {0.0f, 0.0f}, {0.0f, 1.0f}, options);
  EXPECT_LT(start.yaw, 0.0f); // to the right
  EXPECT_FLOAT_EQ(start.forward, options.speed);
  EXPECT_NEAR(start.left, 0.0f, 1e-5f);

  // Turned 0.6 rad right, the way is 0.6 rad to its left: walked there.
  const float turned = 0.6f;
  const PhVector2f heading(std::sin(turned), std::cos(turned));
  const PhWalkCommand turning =
      phFollowPath(path, {0.0f, 0.0f}, heading, options);
  EXPECT_GT(turning.left, 0.0f);
  EXPECT_LE(turning.left, options.sideSpeed + 1e-5f);
  EXPECT_NEAR(std::atan2(turning.left, turning.forward), turned, 1e-3f);
  // The point is atan2(2, 1) = 1.1 rad right of the way: it turns on to the
  // most it may, 0.8 rad, and no further.
  EXPECT_LT(turning.yaw, 0.0f);
  const PhVector2f most(std::sin(0.8f), std::cos(0.8f));
  EXPECT_NEAR(phFollowPath(path, {0.0f, 0.0f}, most, options).yaw, 0.0f, 1e-4f);

  // Facing away from the way altogether, it turns first.
  const PhWalkCommand away =
      phFollowPath(path, {0.0f, 0.0f}, {0.0f, -1.0f}, options);
  EXPECT_FLOAT_EQ(away.forward, 0.0f);
  EXPECT_FLOAT_EQ(away.left, 0.0f);
}

// Following someone: the way ends stopShort before its last point.
TEST(PhPathPlanning, StoppingShortOfTheEnd) {
  const std::vector<PhVector2f> path = {{0.0f, 0.0f}, {0.0f, 2.0f}};
  PhFollowOptions options;
  options.stopShort = 1.0f;
  const PhWalkCommand start =
      phFollowPath(path, {0.0f, 0.0f}, {0.0f, 1.0f}, options);
  EXPECT_NEAR(start.remaining, 1.0f, 1e-5f);
  EXPECT_FALSE(start.arrived);
  const PhWalkCommand there =
      phFollowPath(path, {0.0f, 0.95f}, {0.0f, 1.0f}, options);
  EXPECT_TRUE(there.arrived);
  EXPECT_FLOAT_EQ(there.forward, 0.0f);
}

// Two ways round a box, about as long: the one planned before is kept.
TEST(PhPathPlanning, KeepingToTheWayPlannedBefore) {
  const std::array<float, 4> box = {-0.3f, 0.3f, -0.2f, 0.2f};
  const auto grid = floorWith({box});
  PhPathOptions options;
  const PhVector2f from(0.03f, -1.2f), to(0.03f, 1.2f);
  const auto side = [](const PhPath &path) {
    float x = 0.0f;
    for (const PhVector2f &p : path.points)
      if (std::abs(p.x()) > std::abs(x))
        x = p.x();
    return x;
  };
  const PhPath first = phPlanPath(grid, from, to, options);
  ASSERT_EQ(first.result, PhPathResult::Found);
  EXPECT_GT(side(first), 0.3f); // the right is a little shorter

  const std::vector<PhVector2f> left = {
      {0.0f, -1.2f}, {-0.6f, -0.5f}, {-0.6f, 0.5f}, {0.0f, 1.2f}};
  const PhPath kept = phPlanPath(grid, from, to, options, left);
  ASSERT_EQ(kept.result, PhPathResult::Found);
  EXPECT_LT(side(kept), -0.3f);
  EXPECT_GE(closestTo(kept, box), options.radius - grid.cellSize);

  options.keepPath = 0.0f;
  EXPECT_GT(side(phPlanPath(grid, from, to, options, left)), 0.3f);
}
