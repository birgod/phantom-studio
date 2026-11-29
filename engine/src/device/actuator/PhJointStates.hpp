#pragma once

#include "device/sensor/PhSensors.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

// Where a robot's joints are and how the actuators turning them are doing, as
// a smart servo bus or a simulator reports them each cycle: ROS's
// sensor_msgs/JointState, with what a servo says about itself beside it. What
// a safety supervisor watches, what a policy reads, and what a test rig logs
// to fit an actuator model.
//
// Joint side, after any transmission (a belt that turns the servo 1.25 times
// for the joint's once): radians or metres, per second, newton-metres. A value
// the device does not report is NaN.
struct PhJointState {
  static constexpr float kUnknown = std::numeric_limits<float>::quiet_NaN();

  // The joint's -- an actuator's -- name.
  std::string name;
  float position = kUnknown;
  float velocity = kUnknown;
  // Measured torque or force; NaN unless the device is calibrated for it.
  float effort = kUnknown;
  // The last command the device sent on, after its clamps.
  float goal = kUnknown;
  // The device's own load reading, -1 to 1 of the most it can push: what a
  // hobby servo reports instead of an effort.
  float load = kUnknown;
  float temperature = kUnknown; // degrees C
  float voltage = kUnknown;     // V, at the actuator
  float current = kUnknown;     // A
  // The device's fault bits (its own meanings), 0 when none. Non-zero means
  // the device no longer sends this joint commands until it is told to.
  uint32_t fault = 0;
};

struct PhJointStateFrame {
  static constexpr const char *kKind = "JointStates";
  PhSensorStamp stamp;
  std::vector<PhJointState> joints;
};

using PhJointStateSensor = PhSensorOf<PhJointStateFrame>;
