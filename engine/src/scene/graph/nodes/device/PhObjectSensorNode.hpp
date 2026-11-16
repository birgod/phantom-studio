#pragma once

#include "device/sensor/PhTrackedObjects.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhSensorNode.hpp"

#include <memory>

// What an Object Tracker or a Point Cloud Tracker follows. `objects` is a
// tensor with one row for each: id, x, z, velocity x, velocity z, width, depth,
// motion (0 moving, 1 settling, 2 stopped), height (0 from a scanner across the
// plane), zone (0 for none), u and v in the zone (0 to 1), seconds in it, and
// dwelling (1 once that is the zone's dwell time). `appeared` / `disappeared`
// go off as ids come and go and `dwelled` as one begins to dwell, the id in
// `id` and its zone in `zone`, once for each of them.
class PH_API PhObjectSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObjectSensorNode();
  ~PhObjectSensorNode() override;

  void process() override;
};
