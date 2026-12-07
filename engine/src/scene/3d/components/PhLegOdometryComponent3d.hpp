#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Works out where a walking robot has gone from its legs and its IMU
// (PhLegOdometry) and publishes it as the Pose sensor of an Odometry asset:
// what a SLAM asset takes as its odometrySource.
//
// On the robot's root node (the imported robot, beside its Robot component):
//   - the joints are where `device` says they are (each actuator's feedback,
//     by the joint's name), put through the kinematics of the nodes under
//     this one, so `feet` are found in `baseLink`'s frame;
//   - every sample of `imu` (gyro and specific force along the base's axes as
//     a ROS frame's, as a Simulated IMU or a Serial IMU gives them) sets the
//     attitude and the heading.
// The pose is the base in the odometry frame, which starts where the base was
// when the scene started, level, facing the way the base faced; in scene
// axes, as the imported robot's nodes have them.
//
// The same on the robot (the Robot Supervisor and a Serial IMU) as in a
// simulation (the simulated device and IMU): only the joints' angles and the
// IMU are read, never where the scene has the robot.
class PH_API PhLegOdometryComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLegOdometryComponent3d();
  ~PhLegOdometryComponent3d() override;

  PhLegOdometryComponent3d(const PhLegOdometryComponent3d &) = delete;
  PhLegOdometryComponent3d &
  operator=(const PhLegOdometryComponent3d &) = delete;

  // Whose actuators report the joints: the robot's device.
  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // The body IMU, and which of its IMU sensors (empty: the first).
  PhRef<PhSensorSourceResource> getImu() const;
  void setImu(PhRef<PhSensorSourceResource> imu);
  const std::string &getImuSensor() const;
  void setImuSensor(const std::string &name);
  std::string getImuSensorListStr() const;

  // Where to publish: an Odometry asset (or anything with a Pose sensor).
  PhRef<PhSensorSourceResource> getOutput() const;
  void setOutput(PhRef<PhSensorSourceResource> output);

  // The link the IMU is on and the pose is of, and the feet, by name
  // (spaces between).
  const std::string &getBaseLink() const;
  void setBaseLink(const std::string &name);
  const std::string &getFeet() const;
  void setFeet(const std::string &names);

  // How far above the lowest foot another still counts as standing, m.
  double getContactBand() const;
  void setContactBand(double band);
  // How fast a foot may move against the lowest standing one and still count
  // as standing, m/s.
  double getSlipSpeed() const;
  void setSlipSpeed(double speed);
  // The radius of a round foot about the foot link's origin, m: it rolls.
  double getFootRadius() const;
  void setFootRadius(double radius);

  // Starts again from here: the pose back to zero.
  void reset();

  // The last pose published, in ROS axes (x forward, y left, z up), the
  // heading in degrees, and what it took: the feet standing, the distance
  // walked.
  PhVector3f getPosition() const;
  double getYaw() const;
  int getStance() const;
  double getTravelled() const;
  PhDiagnostic getStatus() const;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
