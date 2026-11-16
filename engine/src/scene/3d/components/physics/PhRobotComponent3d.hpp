#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhSensorSourceResource;

// How a robot and its device share the work.
enum class PhRobotMode {
  // The device's commands move the simulated robot: each joint's actuator
  // (PhActuatorComponent3d) takes its target, as a servo would. A simulated
  // device (PhSensorSourceResource::isSimulated) hears back where the joint got
  // to.
  Drive,
  // The robot is posed where the device measured its joints: a real robot's
  // servos read back, shown live. Its bodies follow kinematically.
  Follow,
};

// Puts a robot's joints in a device's hands. The robot is this node's subtree;
// each joint is a PhJointComponent3d named as the device's actuator for it
// (arm_shoulder_pan, base_left_wheel), hinge or slider. Nothing else is
// assumed: an imported URDF names its joints so, and a robot built by hand
// does by naming its joints the same way.
//
// So the same graph commands the robot whatever stands behind the device --
// its simulation, the servos themselves -- and a real robot can be watched
// through its model.
//
// Coordinates are measured from where each joint's child sat when the scene
// started (its zero), in radians or metres along the joint's axis. A joint the
// device has no actuator for is left alone. Acts while the scene runs.
class PH_API PhRobotComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRobotComponent3d();
  ~PhRobotComponent3d() override;

  PhRobotComponent3d(const PhRobotComponent3d &) = delete;
  PhRobotComponent3d &operator=(const PhRobotComponent3d &) = delete;

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // Changed while the scene runs, it takes effect at once, the joints back at
  // their zeros first.
  PhRobotMode getMode() const;
  void setMode(PhRobotMode mode);

  // The joints found when the scene started and whether the device has an
  // actuator for each, "joint\tstate" per line: what is connected, or why not.
  PhDiagnostic getStatus() const;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
