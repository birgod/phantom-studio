#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Measures a simulated IMU: the body this node rides on (its nearest rigid
// body, itself or an ancestor) is sampled every simulation step and published
// as the samples of a simulated device's IMU sensor -- a Simulated IMU asset.
// Mounted on a robot's IMU link, it is the robot's own IMU in simulation, as
// PhRobotComponent3d is its servos and PhSimulatedCameraComponent3d its camera.
//
// What it reports is what an IMU chip does, at this node:
//   gyro   angular velocity, rad/s
//   accel  specific force (acceleration less gravity), m/s^2: at rest it
//          reads +9.81 straight up
// both along the node's own axes stated as a ROS frame's -- x forward, y left,
// z up: the node's +z, -x and +y, as the URDF importer places a link -- the
// way a chip's datasheet states its axes. So a policy trained on a robot's IMU
// reads the same numbers here.
//
// The acceleration is the change of this point's velocity over the step the
// physics just took; the first step, with nothing to compare, reads the body
// at rest. A device that is not simulated is never written to.
class PH_API PhSimulatedImuComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSimulatedImuComponent3d();
  ~PhSimulatedImuComponent3d() override;

  PhSimulatedImuComponent3d(const PhSimulatedImuComponent3d &) = delete;
  PhSimulatedImuComponent3d &
  operator=(const PhSimulatedImuComponent3d &) = delete;

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // The IMU sensor of the device to fill, by name; empty is its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  // The last sample, as published (x forward, y left, z up).
  PhVector3f getGyro() const;
  PhVector3f getAccel() const;

  // Samples published since the scene started.
  int getSampleCount() const;
  PhDiagnostic getStatus() const;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
