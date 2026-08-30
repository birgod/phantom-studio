#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

class PhPeripheralServer;

// SPI transfer node: on a trigger, clocks the "tx" bytes out on (bus, cs) and
// captures the simultaneously-received bytes into "rx" (full-duplex). Drives
// displays, ADCs and shift registers on the header's SPI bus.
class PH_API PhSpiNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpiNode();
  ~PhSpiNode() override;

  // The pin header this node drives, as "provider:device" ("mock:board").
  // Empty means the only device there is, which is the machine with one board.
  const std::string &device() const;
  void setDevice(const std::string &deviceId);

  int bus() const;
  void setBus(int bus);
  int chipSelect() const;
  void setChipSelect(int cs);
  int mode() const;
  void setMode(int mode);
  int speed() const;
  void setSpeed(int speedHz);

  // Dependency injection for testing; defaults to the engine's subsystem.
  void setPeripheralServer(PhPeripheralServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
