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
  PhVector3f getGoal() const;
  void setGoal(const PhVector3f &goal);
  // Sets the goal and goes.
  void navigateTo(const PhVector3f &goal);
  void stop();

  // The path (PhPathOptions).
  float getRadius() const;
  void setRadius(float metres);
  float getComfort() const;
  void setComfort(float metres);
  float getNearCost() const;
  void setNearCost(float cost);
  bool getUnknownBlocks() const;
  void setUnknownBlocks(bool blocks);
  float getUnknownCost() const;
  void setUnknownCost(float cost);
  float getGoalReach() const;
  void setGoalReach(float metres);
  float getKeepPath() const;
  void setKeepPath(float share);
  float getReplanPeriod() const;
  void setReplanPeriod(float seconds);

  // Following it (PhFollowOptions).
  float getSpeed() const;
  void setSpeed(float metresPerSecond);
  float getYawRate() const;
  void setYawRate(float radiansPerSecond);
  float getLookahead() const;
  void setLookahead(float metres);
  float getYawGain() const;
  void setYawGain(float gain);
  float getTurnInPlace() const;
  void setTurnInPlace(float radians);
  float getArrive() const;
  void setArrive(float metres);
  float getSlowDown() const;
  void setSlowDown(float metres);
  float getMinSpeed() const;
  void setMinSpeed(float metresPerSecond);
  float getSideGain() const;
  void setSideGain(float gain);
  float getStopShort() const;
  void setStopShort(float metres);
  // Facing `faceAt` (a point on the map's floor) as it walks: within
  // `faceOffset` of the way, stepping sideways no faster than `sideSpeed`.
  bool isFace() const;
  void setFace(bool face);
  PhVector3f getFaceAt() const;
  void setFaceAt(const PhVector3f &point);
  float getFaceOffset() const;
  void setFaceOffset(float radians);
  float getSideSpeed() const;
  void setSideSpeed(float metresPerSecond);

  // How to walk now.
  float getCommandX() const;
  float getCommandY() const;
  float getCommandYaw() const;
  PhNavigationState getState() const;
  // Along the path, from the robot to its end; the whole path when planned.
  float getRemaining() const;
  float getPathLength() const;
  // The path's corners on the map's floor, from the robot to the goal.
  std::vector<PhVector3f> getPath() const;
  // Times it planned, since it was last told to go.
  int getPlans() const;
  PhDiagnostic getStatus() const;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
