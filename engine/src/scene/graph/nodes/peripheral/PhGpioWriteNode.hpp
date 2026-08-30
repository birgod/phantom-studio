#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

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

  // The pin header this node drives, as "provider:device" ("mock:board").
  // Empty means the only device there is, which is the machine with one board.
  const std::string &device() const;
  void setDevice(const std::string &deviceId);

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
