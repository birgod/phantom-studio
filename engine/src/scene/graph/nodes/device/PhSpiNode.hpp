#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhPinNode.hpp"

#include <memory>

// SPI transfer node: on a trigger, clocks the "tx" bytes out on (bus, cs) and
// captures the simultaneously-received bytes into "rx" (full-duplex). Drives
// displays, ADCs and shift registers on a pin header device's SPI bus.
class PH_API PhSpiNode : public PhPinNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSpiNode();
  ~PhSpiNode() override;

  int bus() const;
  void setBus(int bus);
  int chipSelect() const;
  void setChipSelect(int cs);
  int mode() const;
  void setMode(int mode);
  int speed() const;
  void setSpeed(int speedHz);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
