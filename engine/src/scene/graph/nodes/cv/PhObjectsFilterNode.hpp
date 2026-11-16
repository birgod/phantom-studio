#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <vector>

class PhTrackingZoneResource;

// Keeps of an Objects frame what a receiver wants, from any source (a tracker,
// Track Objects, Dummy Objects): those in the area, in the zones, old enough,
// seen rather than only expected; the oldest `maxObjects` of them. With
// `normalized`, positions are 0 to 1 across the area (speeds and sizes as
// parts of it), for a content made for no particular room.
//
// Zones say which each is in and for how long, as a tracker's own do: a frame
// whose objects already carry a zone keeps it unless zones are listed here.
class PH_API PhObjectsFilterNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObjectsFilterNode();
  ~PhObjectsFilterNode() override;

  bool getUseArea() const;
  void setUseArea(bool use);
  PhVector2f getAreaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f getAreaMax() const;
  void setAreaMax(const PhVector2f &corner);
  const std::vector<std::shared_ptr<PhTrackingZoneResource>> &getZones() const;
  void
  setZones(const std::vector<std::shared_ptr<PhTrackingZoneResource>> &zones);
  float getMinAge() const;
  void setMinAge(float seconds);
  bool getOnlySeen() const;
  void setOnlySeen(bool only);
  int getMaxObjects() const;
  void setMaxObjects(int count);
  bool getNormalized() const;
  void setNormalized(bool normalized);

  void onStart() override;
  void process() override;
};
