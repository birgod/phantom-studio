#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhPinNode.hpp"

#include <memory>

// Output node: drives a single GPIO line of a pin header device. The boolean
// "level" input sets the pin -- the LED-blink primitive.
//
// `activeLow` inverts the electrical level (LED wired to 3V3 through the pin).
class PH_API PhGpioWriteNode : public PhPinNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpioWriteNode();
  ~PhGpioWriteNode() override;

  int pin() const;
  void setPin(int pin);
  bool activeLow() const;
  void setActiveLow(bool activeLow);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
