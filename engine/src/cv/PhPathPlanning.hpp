#pragma once

#include "cv/PhOccupancyGrid.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <span>
#include <vector>

// Finding a way across a floor's occupancy grid (PhOccupancyGrid.hpp) and
// walking it: what a robot's navigator does between a goal and its walking
// commands. Points are on the grid's floor, the scene's x and z, in metres.

// How far each cell is from the nearest cell in the way, metres from its
// centre to that cell's edge, at most `cap`; row by row as the grid's cells.
// Unknown cells are in the way when `unknownBlocks`; past the grid's edges
// nothing is.
PH_API std::vector<float> phObstacleDistance(const PhOccupancyGridFrame &grid,
                                             float cap,
                                             bool unknownBlocks = false);

struct PhPathOptions {
  // The robot, as a circle about its base: its centre keeps at least this far
  // from anything in the way. A robot turning on the spot sweeps its
  // footprint's corners' circle.
  float radius = 0.25f;
  // Nearer than this to anything in the way costs more, the nearer the more:
  // a path keeps to the middle of a gap and off the walls.
  float comfort = 0.5f;
  // How much more: at `radius` a metre costs 1 + nearCost metres.
  float nearCost = 3.0f;
  // Floor never seen is in the way, or costs this many times as much as floor
  // seen free.
  bool unknownBlocks = false;
  float unknownCost = 2.0f;
  // A goal in the way, or nearer to it than `radius` (a person to follow
  // stands on their own cells), moves to the nearest cell that is not, as
  // far as this.
  float goalReach = 0.6f;
  // Along the way planned before (`previous`), a metre costs this share
  // less: planned again, the way keeps to the old one unless another is
  // clearly better. A robot between two ways round something about as long
  // would otherwise turn from one to the other as the map changes.
  float keepPath = 0.3f;
};

enum class PhPathResult : uint8_t {
  Found,
  // The goal is in the way and no free cell is within goalReach of it.
  GoalBlocked,
  // Nothing joins the robot to the goal.
  NoPath,
};

struct PhPath {
  PhPathResult result = PhPathResult::NoPath;
  // From `from` to the goal: the corners where the way turns.
  std::vector<PhVector2f> points;
  float length = 0.0f;
  // Where the way ends: the goal, or where it moved to.
  PhVector2f goal = PhVector2f(0.0f, 0.0f);
};

// The cheapest way from `from` to `to` on the grid (A* over the cells and
// their eight neighbours, then straightened wherever a straight line keeps
// as far from anything as the cells did). A robot already nearer than
// `radius` to something -- pressed up to a wall, or the map drifted under it
// -- may leave the cells about where it stands. Ways off the grid's edges
// cross unknown floor. `previous` is the way planned before, if any (see
// keepPath).
PH_API PhPath phPlanPath(const PhOccupancyGridFrame &grid,
                         const PhVector2f &from, const PhVector2f &to,
                         const PhPathOptions &options,
                         std::span<const PhVector2f> previous = {});

struct PhFollowOptions {
  // At most, forward in m/s and turning in rad/s.
  float speed = 0.3f;
  float yawRate = 0.8f;
  // Aims this far along the way from where the robot is on it.
  float lookahead = 0.4f;
  // Turns this many rad/s for each radian it aims off.
  float yawGain = 1.5f;
  // Aiming further off than this, in radians, it turns on the spot.
  float turnInPlace = 0.8f;
  // Within this of the goal it is there; within `slowDown` it slows with the
  // distance left, but walks no slower than `minSpeed` (a gait's slowest).
  float arrive = 0.1f;
  float slowDown = 0.5f;
  float minSpeed = 0.08f;
  // Sideways, m/s for each metre off the way (towards it); 0 never.
  float sideGain = 0.0f;
  // The way ends this far short of its last point, along it: a robot
  // following someone stops behind them.
  float stopShort = 0.0f;
  // Facing `faceAt` as it walks (someone it follows, kept in a camera's
  // view): it walks the way's direction in its own frame, forward and
  // sideways (sideways at most `sideSpeed`), and turns to the point, though
  // no more than `faceOffset` rad off the way it walks. Further off the way
  // than turnInPlace + faceOffset, it turns on the spot.
  bool face = false;
  PhVector2f faceAt = PhVector2f(0.0f, 0.0f);
  float faceOffset = 0.8f;
  float sideSpeed = 0.15f;
};

// Walking commands in the robot's own frame, as a velocity command has them:
// forward, to its left (m/s) and turning to its left (rad/s).
struct PhWalkCommand {
  float forward = 0.0f;
  float left = 0.0f;
  float yaw = 0.0f;
  bool arrived = false;
  // Along the way, from where the robot is on it to its end (less
  // stopShort); and how far the robot is off the way.
  float remaining = 0.0f;
  float offPath = 0.0f;
};

// Pure pursuit along `path`: aims at the point `lookahead` further along it
// than where `at` is nearest, turns towards it and walks the faster the
// straighter it faces it. `forward` is the robot's heading on the floor (any
// length).
PH_API PhWalkCommand phFollowPath(const std::vector<PhVector2f> &path,
                                  const PhVector2f &at,
                                  const PhVector2f &forward,
                                  const PhFollowOptions &options);
