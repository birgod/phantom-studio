#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <string>

// A URDF robot's simulation as a device: an actuator for every joint that
// moves, named as the joint, which the robot in a scene carries out
// (PhRobotComponent3d, Drive) and measures. A graph commands it as it would
// the robot's own servos, so swapping this device for theirs is all it takes
// to go from the simulation to the robot.
//
// Joints are position servos (radians, metres) unless named in
// velocityJoints, which are held at a speed instead -- a wheel.
class PhUrdfDeviceResource : public PhDeviceResource {
public:
  PhUrdfDeviceResource();
  ~PhUrdfDeviceResource() override;

  // The URDF file whose joints these are.
  const std::string &getRobot() const;
  void setRobot(const std::string &path);

  // Joints driven at a speed, separated by spaces, commas or lines.
  const std::string &getVelocityJoints() const;
  void setVelocityJoints(const std::string &joints);

  bool isSimulated() const override { return true; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void rebuild();

  std::string _robot;
  std::string _velocityJoints;
};
