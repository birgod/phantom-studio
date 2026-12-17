#pragma once

#include "core/PhDiagnostic.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <vector>

// What a navigator is doing.
enum class PhNavigationState : uint8_t {
  Idle,    // not asked to go anywhere
  Waiting, // no map or pose yet
  Going,
  Arrived,
  NoPath, // the goal is out of reach: walled in, or in the way itself
};

// Walking a robot to a goal on the floor, round what is in the way: plans a
// path on the occupancy grid of the Clearance component on the same node --
// the map with what the depth saw lately laid over it, and where the map has
// the base (phPlanPath) -- again every `replanPeriod`, and follows it
// (phFollowPath). The goal is in the map's frame (the scene's x and z; y is
// not used).
//
// It only says how to walk: `commandX` forward, `commandY` to the left (m/s)
// and `commandYaw` turning left (rad/s), as a velocity command has them. A
// behavior reads them and walks the robot, its own obstacle stop still on.
class PH_API PhNavigatorComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNavigatorComponent3d();
  ~PhNavigatorComponent3d() override;

  PhNavigatorComponent3d(const PhNavigatorComponent3d &) = delete;
  PhNavigatorComponent3d &operator=(const PhNavigatorComponent3d &) = delete;

  // Going to `goal`; off, it stops and commands nothing.
  bool isActive() const;
  void setActive(bool active);
  PhVector3f goal() const;
  void setGoal(const PhVector3f &goal);
  // Sets the goal and goes.
  void navigateTo(const PhVector3f &goal);
  void stop();

  // The path (PhPathOptions).
  float radius() const;
  void setRadius(float metres);
  float comfort() const;
  void setComfort(float metres);
  float nearCost() const;
  void setNearCost(float cost);
  bool unknownBlocks() const;
  void setUnknownBlocks(bool blocks);
  float unknownCost() const;
  void setUnknownCost(float cost);
  float goalReach() const;
  void setGoalReach(float metres);
  float keepPath() const;
  void setKeepPath(float share);
  float replanPeriod() const;
  void setReplanPeriod(float seconds);

  // Following it (PhFollowOptions).
  float speed() const;
  void setSpeed(float metresPerSecond);
  float yawRate() const;
  void setYawRate(float radiansPerSecond);
  float lookahead() const;
  void setLookahead(float metres);
  float yawGain() const;
  void setYawGain(float gain);
  float turnInPlace() const;
  void setTurnInPlace(float radians);
  float arrive() const;
  void setArrive(float metres);
  float slowDown() const;
  void setSlowDown(float metres);
  float minSpeed() const;
  void setMinSpeed(float metresPerSecond);
  float sideGain() const;
  void setSideGain(float gain);
  float stopShort() const;
  void setStopShort(float metres);
  // Facing `faceAt` (a point on the map's floor) as it walks: within
  // `faceOffset` of the way, stepping sideways no faster than `sideSpeed`.
  bool isFace() const;
  void setFace(bool face);
  PhVector3f faceAt() const;
  void setFaceAt(const PhVector3f &point);
  float faceOffset() const;
  void setFaceOffset(float radians);
  float sideSpeed() const;
  void setSideSpeed(float metresPerSecond);

  // How to walk now.
  float commandX() const;
  float commandY() const;
  float commandYaw() const;
  PhNavigationState state() const;
  // Along the path, from the robot to its end; the whole path when planned.
  float remaining() const;
  float pathLength() const;
  // The path's corners on the map's floor, from the robot to the goal.
  std::vector<PhVector3f> path() const;
  // Times it planned, since it was last told to go.
  int plans() const;
  PhDiagnostic status() const;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
