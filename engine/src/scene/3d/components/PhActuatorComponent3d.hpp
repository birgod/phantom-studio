#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhPhysicsTypes.hpp"
#include "PhRef.hpp"
#include <memory>

class PhJointComponent3d;

// Drives a target joint through the physics backend. The `control` value is the
// command (torque for Motor, target position/velocity for Position/Velocity);
// it flows to the backend through the scene physics snapshot each step, so
// setting it from a controller / node / UI moves the joint.
class PH_API PhActuatorComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhActuatorComponent3d();
  ~PhActuatorComponent3d() override;

  PhActuatorComponent3d(const PhActuatorComponent3d &) = delete;
  PhActuatorComponent3d &operator=(const PhActuatorComponent3d &) = delete;

  PhRef<PhJointComponent3d> getTargetJoint() const;
  void setTargetJoint(PhRef<PhJointComponent3d> joint);

  PhPhysicsActuatorType getActuatorType() const;
  void setActuatorType(PhPhysicsActuatorType type);

  float getGear() const;
  void setGear(float gear);

  float getControlMin() const;
  void setControlMin(float value);

  float getControlMax() const;
  void setControlMax(float value);

  float getControl() const;
  void setControl(float value);
};
