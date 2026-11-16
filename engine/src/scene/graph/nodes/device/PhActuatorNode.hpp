#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Commands one actuator of a device: the "value" input is its target, in the
// actuator's units (radians for a servo, 0..1 for a level, 0/1 for a switch).
// A command is sent when the value changes, not every frame -- the device
// holds the last one -- and the device is in use, and so driven, only while
// the graph is loaded: unloading it leaves the servo limp and the relay off.
//
// "target" is what the actuator was told after clamping to its range;
// "feedback" is what it measured, when it can ("hasFeedback").
class PH_API PhActuatorNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhActuatorNode();
  ~PhActuatorNode() override;

  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  // Which of the device's actuators, by name; empty is the first one.
  const std::string &actuator() const;
  void setActuator(const std::string &name);
  // The device's actuators, one per line (options_method).
  std::string getActuatorListStr() const;

  void process() override;

protected:
  void onLoad() override;
};
