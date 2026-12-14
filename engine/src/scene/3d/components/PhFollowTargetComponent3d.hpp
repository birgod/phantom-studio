#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Something for a robot to follow, found by its depth camera alone: what
// stands above the floor (between `low` and `high`), grouped from above
// (phGroupCells) and followed from frame to frame in the map's frame
// (PhObjectTracker), the camera placed by the pose the Clearance component on
// the same node reads (a SLAM asset's) and heights taken from the floor the
// depth sees (phLevelledDepth). Groups larger than `largest` across are walls
// and furniture, left out.
//
// Made `active`, it takes the nearest thing within `acquireRange` and
// `acquireAngle` of the robot's heading -- someone standing in front of it --
// and keeps it by its id. Lost (out of
// view, or hidden), it is taken to go on as it went for up to `predictTime`,
// and the nearest thing to where it would be now is taken again, within
// `reacquireDistance` plus how far it would have walked. It says where the
// target is (or would be), for a navigator to go to and stop `keepDistance`
// short of along its path (the navigator's stopShort); and how far it is and
// how far to the left of the robot's heading (`bearing`), to face it.
// `peopleOnly` takes only what looks like a person's legs (phLooksLikeLegs):
// narrow, and going on up out of the view of a camera low over the floor,
// seen so a few times; what is surely no person is not followed then. A pole
// or a chair's leg looks the same.
class PH_API PhFollowTargetComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFollowTargetComponent3d();
  ~PhFollowTargetComponent3d() override;

  PhFollowTargetComponent3d(const PhFollowTargetComponent3d &) = delete;
  PhFollowTargetComponent3d &
  operator=(const PhFollowTargetComponent3d &) = delete;

  // Looking for a target and keeping it; off, it lets it go.
  bool isActive() const;
  void setActive(bool active);

  // The depth camera; empty, the Clearance component's. Which depth sensor
  // (empty: the first).
  PhRef<PhSensorSourceResource> getDepthSource() const;
  void setDepthSource(PhRef<PhSensorSourceResource> source);
  const std::string &getDepthSensor() const;
  void setDepthSensor(const std::string &name);
  std::string getDepthSensorListStr() const;
  // How far along the view the depth is taken, metres.
  float getRange() const;
  void setRange(float metres);

  // What counts: from `low` to `high` over the floor, in cells `cellSize`
  // across joined `groupDistance` apart, at most `largest` across.
  float getLow() const;
  void setLow(float metres);
  float getHigh() const;
  void setHigh(float metres);
  float getCellSize() const;
  void setCellSize(float metres);
  float getGroupDistance() const;
  void setGroupDistance(float metres);
  float getLargest() const;
  void setLargest(float metres);

  // Following it from frame to frame (PhObjectTrackerOptions).
  float getTrackDistance() const;
  void setTrackDistance(float metres);
  float getLostTime() const;
  void setLostTime(float seconds);
  float getStopSpeed() const;
  void setStopSpeed(float metresPerSecond);

  // Which to take.
  float getAcquireRange() const;
  void setAcquireRange(float metres);
  float getAcquireAngle() const;
  void setAcquireAngle(float degrees);
  float getReacquireDistance() const;
  void setReacquireDistance(float metres);
  float getPredictTime() const;
  void setPredictTime(float seconds);
  // How far behind it to stay.
  float getKeepDistance() const;
  void setKeepDistance(float metres);
  // The map keeps the target in the way wherever a keyframe saw it, on the
  // very way a robot following it walks: the Clearance component takes the
  // cells this near the target's trail as free (PhClearanceComponent3d::
  // setPassedBy), not those where it is now. 0 leaves them.
  float getTrailRadius() const;
  void setTrailRadius(float metres);
  // Only what has looked like a person's legs is taken; a leg is at most
  // `legWidth` wide.
  bool isPeopleOnly() const;
  void setPeopleOnly(bool only);
  float getLegWidth() const;
  void setLegWidth(float metres);

  // A target is kept now (seen, or where it was going for up to lostTime).
  bool isTracking() const;
  int getTargetId() const;
  // On the map's floor (y the floor's); lost, where it would be now.
  PhVector3f getTarget() const;
  float getTargetSpeed() const;
  // From the base to the target, metres; and to the left of its heading,
  // radians.
  float getDistance() const;
  float getBearing() const;
  // For how long the target has not been seen (hidden, out of view, or
  // lost); 0 while it is.
  float getLostFor() const;
  // The target has looked like a person; things seen in the last frame that
  // have.
  bool isTargetPerson() const;
  int getPeopleSeen() const;
  // Half the depth camera's view across, at its narrower side; 0 before the
  // first depth frame.
  float getViewAngle() const;
  // Things found in the last frame.
  int getObjects() const;
  PhDiagnostic getStatus() const;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
