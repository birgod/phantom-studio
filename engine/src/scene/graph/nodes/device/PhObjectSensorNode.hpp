#pragma once

#include "PhApi.hpp"
#include "PhSensorNode.hpp"
#include "PhTrackedObjects.hpp"
#include <memory>

// What an Object Tracker follows. `objects` is a tensor with one row for each:
// id, x, z, velocity x, velocity z, width, depth, motion (0 moving, 1 settling,
// 2 stopped), and `appeared` / `disappeared` go off as ids come and go, the id
// in `id`, once for each of them.
class PH_API PhObjectSensorNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObjectSensorNode();
  ~PhObjectSensorNode() override;

  void process() override;
};
