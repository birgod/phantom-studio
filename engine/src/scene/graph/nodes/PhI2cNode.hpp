#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>

class PhPeripheralServer;

// I2C transfer node: on a trigger, writes the "tx" bytes to a device `address`
// on `bus`, then reads `readLength` bytes back into "rx". Drives sensors and
// peripherals on the header's I2C bus via PhPeripheralServer (any board).
class PH_API PhI2cNode : public PhGraphNode {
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

  // Dependency injection for testing; defaults to the engine's subsystem.
  void setPeripheralServer(PhPeripheralServer *server);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
