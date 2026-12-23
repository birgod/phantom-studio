#pragma once

#include "graph/nodes/device/PhPinNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Input node: the voltage on an analog pin of a pin header device, every
// frame, as 0..1 of what the pin measures at most: a knob, a light sensor, a
// pressure pad. Only the pins that measure one are in its dropdown.
class PH_API PhAnalogReadNode : public PhPinNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAnalogReadNode();
  ~PhAnalogReadNode() override;

  int pin() const;
  void setPin(int pin);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
