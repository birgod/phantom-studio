#pragma once

#include "core/PhRef.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>

class PhModelResource;

// Runs a legged robot's walking policy (ml/PhLocomotionPolicy.hpp) on a clock
// of its own: every period the model's contract asks for (50 Hz for most), it
// reads the body IMU and the joints, builds the observation as the policy was
// trained on, runs the model and commands the joints -- on its own thread, so
// rendering, a SLAM or a speech model cannot hold it up. How late each step
// was and how long the model took are in its status.
//
// It commands the actuators of `device` named as the policy's joints. That is
// usually a Robot Supervisor, which passes the commands on only while it is
// Active and keeps them within the joints' limits; for a simulation, the
// simulated device. Nothing is commanded until `active`; a step that cannot be
// built (no IMU sample yet, a joint with no reading) commands nothing.
class PH_API PhLocomotionPolicyResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhLocomotionPolicyResource();
  ~PhLocomotionPolicyResource() override;

  // The exported policy (ONNX), carrying its contract in its metadata.
  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);

  // Whose actuators it commands, by the policy's joint names.
  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // The source of the body IMU (its first Imu sensor), mounted with the body's
  // axes: x forward, y left, z up.
  PhRef<PhSensorSourceResource> getImu() const;
  void setImu(PhRef<PhSensorSourceResource> imu);

  // Whether it commands the joints. Made active, it starts from a fresh
  // history.
  bool getActive() const;
  void setActive(bool active);

  // The velocity it is asked to walk at, body frame: forward and left m/s,
  // yaw rate rad/s. Clamped to the ranges the policy was trained on.
  float getCommandX() const;
  void setCommandX(float vx);
  float getCommandY() const;
  void setCommandY(float vy);
  float getCommandYaw() const;
  void setCommandYaw(float wz);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override;
};
