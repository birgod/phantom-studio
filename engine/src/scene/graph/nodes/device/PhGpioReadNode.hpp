#pragma once

#include "device/pin/PhPin.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhPinNode.hpp"

#include <memory>

// Input node: samples a single GPIO line of a pin header device every frame and
// outputs its logical level, pulsing "rising"/"falling" exec outputs on a
// transition (a button primitive). Edge detection is poll-based (per frame);
// hardware interrupt-backed events are a later enhancement, transparent to this
// interface.
//
// `pull` biases a floating input; `activeLow` treats a low electrical level as
// logical true (button wired to ground).
class PH_API PhGpioReadNode : public PhPinNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpioReadNode();
  ~PhGpioReadNode() override;

  int pin() const;
  void setPin(int pin);
  PhPinPull pull() const;
  void setPull(PhPinPull pull);
  bool activeLow() const;
  void setActiveLow(bool activeLow);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
