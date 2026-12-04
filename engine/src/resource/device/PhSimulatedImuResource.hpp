#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>

// An IMU that a scene measures: the stand-in for a real IMU while the rest is
// simulated. It offers what an IMU board does --
//   "Imu"  IMU sensor (PhImuSensor): angular velocity and specific force
// -- but opens nothing: an IMU node in a 3D scene measures the body it rides
// on (PhSimulatedImuComponent3d). So whatever reads an IMU (a walking policy,
// a supervisor's tilt check) is pointed at this in simulation and at the real
// IMU's asset on the robot, and nothing else changes.
class PH_API PhSimulatedImuResource : public PhDeviceResource {
private:
  std::shared_ptr<PhImuSensor> _imu;

public:
  PhSimulatedImuResource();
  ~PhSimulatedImuResource() override;

  bool isSimulated() const override { return true; }

protected:
  // Nothing to open: the scene that measures it is its driver.
  void onEnable() override;
  void onDisable() override;
};
