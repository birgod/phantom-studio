#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <vector>

class PhTrackingZoneResource;

// Things being followed, made up: an "Objects" sensor as an Object Tracker or
// a Point Cloud Tracker has one, with nothing in front of any sensor. For
// building and trying what listens (Object OSC Send, a content, the zones and
// their dwell) before the scanners are in the room.
//
// `wanderers` walk about the area at `speed`, turning now and then and off its
// edges; with a `lifetime` each goes after that many seconds and a new one
// comes, so appeared / disappeared go off too. `fixed` are where they are told
// to be (x, z each), and keep their ids for as long as they are listed --
// what a graph drives from a mouse or a touch to try one by hand.
class PH_API PhDummyObjectsResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhDummyObjectsResource();
  ~PhDummyObjectsResource() override;

  int getWanderers() const;
  void setWanderers(int count);
  float getSpeed() const;
  void setSpeed(float metresPerSecond);
  float getLifetime() const;
  void setLifetime(float seconds);
  float getSize() const;
  void setSize(float metres);
  // (x, z) corner to corner, as a tracker's area.
  PhVector2f getAreaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f getAreaMax() const;
  void setAreaMax(const PhVector2f &corner);
  std::vector<PhVector2f> getFixed() const;
  void setFixed(const std::vector<PhVector2f> &positions);
  std::vector<std::shared_ptr<PhTrackingZoneResource>> getZones() const;
  void
  setZones(const std::vector<std::shared_ptr<PhTrackingZoneResource>> &zones);
  // Frames a second.
  float getRate() const;
  void setRate(float hz);
  // The same walks every time from the same seed.
  int getSeed() const;
  void setSeed(int seed);

protected:
  void onEnable() override;
  void onDisable() override;
};
