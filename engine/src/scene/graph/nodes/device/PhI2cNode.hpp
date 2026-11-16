#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/nodes/device/PhPinNode.hpp"

#include <memory>

// I2C transfer node: on a trigger, writes the "tx" bytes to a device `address`
// on `bus`, then reads `readLength` bytes back into "rx". Drives sensors and
// peripherals on a pin header device's I2C bus.
class PH_API PhI2cNode : public PhPinNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhI2cNode();
  ~PhI2cNode() override;

  int bus() const;
  void setBus(int bus);
  int address() const;
  void setAddress(int address);
  int readLength() const;
  void setReadLength(int length);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
