#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhPeripheral.hpp"
#include <memory>
#include <string>

class PhPeripheralServer;

// Input node: samples a single GPIO line via PhPeripheralServer every frame and
// outputs its logical level, pulsing "rising"/"falling" exec outputs on a
// transition (a button primitive). Edge detection is poll-based (per frame);
// hardware interrupt-backed events are a later enhancement, transparent to this
// interface.
//
// `pull` biases a floating input; `activeLow` treats a low electrical level as
// logical true (button wired to ground).
class PH_API PhGpioReadNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGpioReadNode();
  ~PhGpioReadNode() override;

  // The pin header this node drives, as "provider:device" ("mock:board").
  // Empty means the only device there is, which is the machine with one board.
  const std::string &device() const;
  void setDevice(const std::string &deviceId);

  int pin() const;
  void setPin(int pin);
  PhPinPull pull() const;
  void setPull(PhPinPull pull);
  bool activeLow() const;
  void setActiveLow(bool activeLow);

  // Dependency injection for testing; defaults to the engine's subsystem.
  void setPeripheralServer(PhPeripheralServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
