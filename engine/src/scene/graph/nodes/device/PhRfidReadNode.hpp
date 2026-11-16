#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhSensorNode.hpp"

#include <memory>

// Source node: the Tag sensor of an RFID reader device. "uid" and "cardType"
// describe the tag, "present" says whether one is there, and the exec pins
// fire on the edges -- every edge, from the sensor's history, so a quick tap
// between two steps still fires both.
//
// The pins outlive the tag: after a card leaves, "uid" still carries the one
// that was last read, so a graph can act on the departure with the identity in
// hand.
class PH_API PhRfidReadNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRfidReadNode();
  ~PhRfidReadNode() override;

  void process() override;
};
