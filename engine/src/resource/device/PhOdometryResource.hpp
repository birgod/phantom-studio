#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>

// Where a robot's own motion says its base is: odometry that a scene works
// out (a Leg Odometry component on a walking robot) rather than a device
// that measures it. It offers
//   "Odometry"  Pose sensor (PhPoseSensor): the base in its odometry frame,
//               scene axes
// -- what a SLAM asset takes as its odometrySource, and what a ROS Publisher
// sends on. Opens nothing: the scene that works it out is its driver, on the
// robot as in a simulation.
class PH_API PhOdometryResource : public PhDeviceResource {
private:
  std::shared_ptr<PhPoseSensor> _pose;

public:
  PhOdometryResource();
  ~PhOdometryResource() override;

protected:
  void onEnable() override;
  void onDisable() override;
};
