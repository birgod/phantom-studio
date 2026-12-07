#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// How much room a robot has on the floor, each way: what an obstacle stop
// slows and stops by. Reads a map's occupancy grid and where the map has the
// robot -- both from `source`, a SLAM asset (its OccupancyGrid and Pose
// sensors) or anything with the two -- and measures from the robot's
// footprint, a `length` by `width` rectangle about its base (phClearance).
//
// The pose is of whatever the source tracks; `poseOnRobot` and
// `poseOnRobotRotation` say where that sits on the base (for a SLAM asset,
// its camera: the same values as its cameraOnRobot and
// cameraOnRobotRotation). Directions are the base's own, on the floor.
//
// It measures only: a behavior reads `ahead`, `behind`, `left`, `right` and
// `nearest` and limits its commands. Not `valid` while there is no grid yet or
// the pose is older than `poseTimeout`.
class PH_API PhClearanceComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhClearanceComponent3d();
  ~PhClearanceComponent3d() override;

  PhClearanceComponent3d(const PhClearanceComponent3d &) = delete;
  PhClearanceComponent3d &operator=(const PhClearanceComponent3d &) = delete;

  // The map and the pose, and which of its sensors (empty: the first).
  PhRef<PhSensorSourceResource> getSource() const;
  void setSource(PhRef<PhSensorSourceResource> source);
  const std::string &getGridSensor() const;
  void setGridSensor(const std::string &name);
  std::string getGridSensorListStr() const;
  const std::string &getPoseSensor() const;
  void setPoseSensor(const std::string &name);
  std::string getPoseSensorListStr() const;

  // Where the tracked pose sits on the base, in the base's scene axes (x
  // right, y up, z forward), metres; and how it is turned, degrees as a
  // node's rotation is (x tilts it down).
  PhVector3f getPoseOnRobot() const;
  void setPoseOnRobot(const PhVector3f &position);
  PhVector3f getPoseOnRobotRotation() const;
  void setPoseOnRobotRotation(const PhVector3f &degrees);

  // The footprint about the base's origin, metres: along its heading, across.
  float getLength() const;
  void setLength(float metres);
  float getWidth() const;
  void setWidth(float metres);
  // How far it looks, metres: the most any direction reads.
  float getRange() const;
  void setRange(float metres);
  // Floor never seen counts as in the way.
  bool getUnknownBlocks() const;
  void setUnknownBlocks(bool blocks);
  // Seconds the pose may be old and still count.
  float getPoseTimeout() const;
  void setPoseTimeout(float seconds);

  // The room, metres from the footprint's edge, `range` when nothing is
  // within it.
  float getAhead() const;
  float getBehind() const;
  float getLeft() const;
  float getRight() const;
  float getNearest() const;
  // Occupied cells under the footprint.
  int getInside() const;
  bool isValid() const;
  PhDiagnostic getStatus() const;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
