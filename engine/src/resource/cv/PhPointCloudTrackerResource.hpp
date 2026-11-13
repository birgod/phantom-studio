#pragma once

#include "PhApi.hpp"
#include "PhProcessorResource.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>
#include <vector>

// Depth cameras and 3D LiDARs looking at a floor (or a table), as the things
// standing on it: a device with an "Objects" sensor (each with an id for as
// long as it is there, where it is on the floor, how fast it goes, how big and
// how tall it is), a "Points" sensor (what stood above the floor, coloured by
// what it was taken for) and a "Map" sensor (a picture from above, for the
// preview).
//
// Positions are on the floor, (x, z) in metres, as on the Object Tracker's
// plane. Say where each sensor is: x, height and z, then yaw, tilt and roll --
// or point it at the floor and Find Floor, which works out the height, tilt and
// roll from the largest flat thing it sees. What stands between Lowest and
// Highest above the floor is what is looked at; seen from above, it comes
// together in cells, and the cells that touch are one thing. With nothing
// there, Learn Background: what is always there is left out.
class PhTrackingZoneResource;

// What the Map picture shows: the floor from above, or the first ring zone
// opened out -- round it across, up it upwards, as a round screen would be
// laid flat.
enum class PhTrackingMapView { Top, Around };

class PH_API PhPointCloudTrackerResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPointCloudTrackerResource();
  ~PhPointCloudTrackerResource() override;

  std::vector<std::shared_ptr<PhSensorSourceResource>> getSources() const;
  void setSources(
      const std::vector<std::shared_ptr<PhSensorSourceResource>> &sources);
  const std::string &getSensor() const;
  std::string getSensorListStr() const;
  void setSensor(const std::string &name);
  // Every stride-th pixel of a depth picture each way.
  int getStride() const;
  void setStride(int stride);
  // x, height and z in metres, for each source. One without is a metre over
  // the origin.
  std::vector<PhVector3f> getPositions() const;
  void setPositions(const std::vector<PhVector3f> &positions);
  // Yaw, tilt (down) and roll (its right side up) in degrees, for each source.
  std::vector<PhVector3f> getRotations() const;
  void setRotations(const std::vector<PhVector3f> &rotations);

  // What to look at: from this high above the floor to that.
  float getLowest() const;
  void setLowest(float metres);
  float getHighest() const;
  void setHighest(float metres);
  // (x, z) corner to corner. Both the same is everywhere.
  PhVector2f getAreaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f getAreaMax() const;
  void setAreaMax(const PhVector2f &corner);
  // Where to look within the area and what the places in it are: boxes and
  // rings that hold what is tracked or leave it out, and that an object is said
  // to be in (PhTrackedObject::zone, dwell).
  std::vector<std::shared_ptr<PhTrackingZoneResource>> getZones() const;
  void
  setZones(const std::vector<std::shared_ptr<PhTrackingZoneResource>> &zones);
  PhTrackingMapView getMapView() const;
  void setMapView(PhTrackingMapView view);

  float getCellSize() const;
  void setCellSize(float metres);
  int getFewestPoints() const;
  void setFewestPoints(int points);
  float getGroupDistance() const;
  void setGroupDistance(float metres);
  float getSmallestObject() const;
  void setSmallestObject(float metres);
  float getLargestObject() const;
  void setLargestObject(float metres);

  float getTrackDistance() const;
  void setTrackDistance(float metres);
  float getAppearTime() const;
  void setAppearTime(float seconds);
  float getLostTime() const;
  void setLostTime(float seconds);
  float getStopSpeed() const;
  void setStopSpeed(float metresPerSecond);
  float getSettleTime() const;
  void setSettleTime(float seconds);
  float getStopTime() const;
  void setStopTime(float seconds);
  float getMeasurementNoise() const;
  void setMeasurementNoise(float metres);
  float getManoeuvre() const;
  void setManoeuvre(float metresPerSecondSquared);

  float getBackgroundMargin() const;
  void setBackgroundMargin(float metres);
  // PhFloorBackground::save().
  std::vector<float> getBackground() const;
  void setBackground(const std::vector<float> &background);

  // Each source's height, tilt and roll from the floor it sees next.
  void findFloor();
  // Watch for a second with nothing there. It carries on while it does.
  void learnBackground();
  void clearBackground();
  bool isLearning() const;

  std::string getStatus() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
