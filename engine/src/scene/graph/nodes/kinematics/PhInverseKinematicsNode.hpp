#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/kinematics/PhKinematicsNode.hpp"

#include <memory>
#include <string>

// Where the joints must be for the tip to reach a place: "position" (and, as
// far as `rotationWeight` asks, "rotation", Euler degrees as the property panel
// shows them) in the robot's frame. Out come the coordinates for an Actuator
// Array to command, and whether the tip gets there.
//
// It starts from where the robot is -- "seed", an Actuator Array's "feedback"
// -- else from its last answer, so the answer is the nearest one and the arm
// does not swing round to another. A place it cannot reach gets the nearest it
// can, with "reached" false and the distance left in "positionError" (metres)
// and "rotationError" (degrees). Joints stay within their limits.
//
// Solved when the target, the robot or a setting changes. `provider` chooses
// the solver (ProviderServer.getNames("kinematics")); empty is the engine's
// own.
class PH_API PhInverseKinematicsNode : public PhKinematicsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhInverseKinematicsNode();
  ~PhInverseKinematicsNode() override;

  // 0 asks only where the tip is; 1 weighs a radian off as much as the robot's
  // reach off.
  double rotationWeight() const;
  void setRotationWeight(double weight);
  // Close enough: metres, and degrees.
  double tolerance() const;
  void setTolerance(double metres);
  double angleTolerance() const;
  void setAngleTolerance(double degrees);
  const std::string &provider() const;
  void setProvider(const std::string &name);

  void process() override;

protected:
  void onStart() override;
};
