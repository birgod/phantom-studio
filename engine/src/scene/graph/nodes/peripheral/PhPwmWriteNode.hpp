#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

class PhPeripheralServer;

// Output node: drives a hardware PWM channel via PhPeripheralServer. The "duty"
// input (0..1) sets the pulse width — LED dimming and servo control. `pin` must
// be a PWM-capable line on the active board (e.g. BCM 12/13/18/19 on a Pi).
class PH_API PhPwmWriteNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPwmWriteNode();
  ~PhPwmWriteNode() override;

  // The pin header this node drives, as "provider:device" ("mock:board").
  // Empty means the only device there is, which is the machine with one board.
  const std::string &device() const;
  void setDevice(const std::string &deviceId);

  int pin() const;
  void setPin(int pin);
  int frequency() const;
  void setFrequency(int frequencyHz);

  // Dependency injection for testing; defaults to the engine's subsystem.
  void setPeripheralServer(PhPeripheralServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
