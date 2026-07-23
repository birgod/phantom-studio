#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>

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
