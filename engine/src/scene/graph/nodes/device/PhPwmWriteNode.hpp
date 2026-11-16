#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhPinNode.hpp"

#include <memory>

// Output node: drives a hardware PWM channel of a pin header device. The
// "duty" input (0..1) sets the pulse width -- LED dimming and servo control.
// `pin` must be a PWM-capable line of the device (e.g. BCM 12/13/18/19 on a
// Pi), which is all its dropdown offers.
class PH_API PhPwmWriteNode : public PhPinNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPwmWriteNode();
  ~PhPwmWriteNode() override;

  int pin() const;
  void setPin(int pin);
  int frequency() const;
  void setFrequency(int frequencyHz);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
