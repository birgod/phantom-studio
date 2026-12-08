#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>
#include <vector>

class PhSensorSourceResource;
struct PhOccupancyGridFrame;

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
// With a `depthSource` -- the camera the pose tracks, a SLAM asset's own --
// what it has seen within `liveRange` over the last `liveMemory` seconds is
// laid over the grid first (PhLiveOccupancy): the map is rebuilt from
// keyframes about once a second and never clears what went away, the depth
// frame is a fifteenth of a second old. Heights are taken from the plane the
// depth's floor lies on (phFloorPlane), not the pose's up: a SLAM pose's tilt
// is a few degrees off after a turn, which lifts the far floor into the way.
// `obstacleLow` and `obstacleHigh` are the SLAM asset's.
//
// It measures only: a behavior reads `ahead`, `behind`, `left`, `right`,
// `nearest` and `turn` and limits its commands. Not `valid` while there is no
// grid yet or the pose is older than `poseTimeout`.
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

  // What the tracked camera sees now, and which of its depth sensors (empty:
  // the first). Empty: the map alone.
  PhRef<PhSensorSourceResource> getDepthSource() const;
  void setDepthSource(PhRef<PhSensorSourceResource> source);
  const std::string &getDepthSensor() const;
  void setDepthSensor(const std::string &name);
  std::string getDepthSensorListStr() const;
  // Over the floor, metres: what is between is in the way, as the map has it.
  float getObstacleLow() const;
  void setObstacleLow(float metres);
  float getObstacleHigh() const;
  void setObstacleHigh(float metres);
  // How far the depth is taken, metres along the view.
  float getLiveRange() const;
  void setLiveRange(float metres);
  // Seconds what the depth saw of a cell counts over the map.
  float getLiveMemory() const;
  void setLiveMemory(float seconds);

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
  // Room to turn on the spot: from the footprint's corners' circle.
  float getTurn() const;
  // Occupied cells under the footprint.
  int getInside() const;
  // The depth is coming; what it saw lately changed these cells of the map:
  // in the way where the map had not, free where the map had in the way.
  bool isLive() const;
  int getLiveOccupied() const;
  int getLiveFreed() const;
  bool isValid() const;
  PhDiagnostic getStatus() const;

  // What it measured on last -- the grid, with what the depth saw lately
  // laid over it -- and where the base was on it: its position and heading
  // on the floor (the scene's x and z). Null while not valid. A navigator on
  // the same node plans on it.
  std::shared_ptr<const PhOccupancyGridFrame> getGrid() const;
  PhVector2f getBasePosition() const;
  PhVector2f getBaseHeading() const;

  // Where something that moves has passed -- a person being followed, as the
  // Follow Target component on the same node sets it; empty for nothing. The
  // map keeps it in the way at every keyframe it was in, and the trail it
  // leaves there is just where a robot following it walks: the map's cells
  // within `radius` of these points are taken as free. What the depth saw
  // lately is laid over them after, as over the rest of the map.
  void setPassedBy(std::vector<PhVector2f> points, float radius);

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
