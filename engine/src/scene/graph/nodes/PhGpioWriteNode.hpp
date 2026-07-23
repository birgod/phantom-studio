#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>

class PhPeripheralServer;

// Output node: drives a single GPIO line via PhPeripheralServer (any registered
// board). The boolean "level" input sets the pin; with a real backend this is
// the LED-blink primitive, and with the built-in mock it toggles a simulated
// pin so the graph runs on a desktop with no hardware.
//
// `activeLow` inverts the electrical level (LED wired to 3V3 through the pin).
class PH_API PhGpioWriteNode : public PhGraphNode {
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

  // Dependency injection for testing; defaults to the engine's subsystem.
  void setPeripheralServer(PhPeripheralServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
