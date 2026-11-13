#pragma once

#include "PhApi.hpp"
#include "PhProcessorResource.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>
#include <vector>

// 2D LiDARs on one plane, as the things moving on it: a device with an
// "Objects" sensor (each with an id for as long as it is there, a position, a
// speed and whether it has stopped), a "Returns" sensor (what is left of the
// scans, together) and a "Map" sensor (a picture from above, for the preview).
//
// The plane is a floor or a wall: positions are (x, z) on it, in metres. Choose
// the scanners and say where each is, as (x, z, yaw) the way a node at that
// place would be: 0 yaw looks along +z, and yaw turns it towards +x. Where they
// overlap their returns come together before anything is grouped, so something
// seen by two is one thing. With nobody there, Learn Background: what is always
// there is left out.
class PhTrackingZoneResource;

class PH_API PhObjectTrackerResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhObjectTrackerResource();
  ~PhObjectTrackerResource() override;

  std::vector<std::shared_ptr<PhSensorSourceResource>> getSources() const;
  void setSources(
      const std::vector<std::shared_ptr<PhSensorSourceResource>> &sources);
  const std::string &getSensor() const;
  std::string getSensorListStr() const;
  void setSensor(const std::string &name);
  // x, z in metres and yaw in degrees, for each source. One without is at the
  // origin, looking along +z.
  std::vector<PhVector3f> getPlacements() const;
  void setPlacements(const std::vector<PhVector3f> &placements);
  // Those mounted upside down, whose scan runs the other way round.
  std::vector<bool> getFlipped() const;
  void setFlipped(const std::vector<bool> &flipped);

  // What to look at, (x, z) corner to corner. Both the same is everywhere.
  PhVector2f getAreaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f getAreaMax() const;
  void setAreaMax(const PhVector2f &corner);
  // Within the area: where to look and where not to, and the places an object
  // is said to be in. Asked of the plane alone (a zone's heights do not apply).
  std::vector<std::shared_ptr<PhTrackingZoneResource>> getZones() const;
  void
  setZones(const std::vector<std::shared_ptr<PhTrackingZoneResource>> &zones);

  float getGroupDistance() const;
  void setGroupDistance(float metres);
  int getFewestPoints() const;
  void setFewestPoints(int points);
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
  // For each source in turn, its number of beams and then the range of each.
  std::vector<float> getBackground() const;
  void setBackground(const std::vector<float> &background);

  // Watch for this long, with nobody there. It carries on while it does.
  void learnBackground();
  void clearBackground();
  bool isLearning() const;

  std::string getStatus() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
