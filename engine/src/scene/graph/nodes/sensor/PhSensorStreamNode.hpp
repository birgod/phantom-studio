#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhSensor.hpp"
#include <memory>

// Picks one stream out of a frame set: the image of an image stream, or the
// readings of any other -- an accelerometer's vector, a rangefinder's
// distance, a scan's ranges. "values" carries every reading as a 1-D tensor
// for ML nodes; "value" and "vector" are the first one and first three, for
// wiring into math and scene nodes without one.
//
// What a source node does not pull out by name (motion, range, a second
// infrared camera) is reached through this.
class PH_API PhSensorStreamNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSensorStreamNode();
  ~PhSensorStreamNode() override;

  PhSensorStreamKind kind() const;
  void setKind(PhSensorStreamKind kind);
  int index() const;
  void setIndex(int index);

  void process() override;
};
