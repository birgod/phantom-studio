#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhDeviceResource;
class PhPinAccess;

// Base of the nodes that drive a pin header: GPIO Read / Write, PWM Write,
// I2C, SPI. Holds what they share -- the device asset and its activation while
// the graph is loaded -- so each derived node only claims its line or bus at
// start and uses it.
//
// The device is any device that offers pin access (PhPinAccess): a board's
// own header, a USB adapter, whatever a plugin drives. A pin number is the
// device's own, so two nodes on pin 17 of two devices drive two lines.
class PH_API PhPinNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPinNode();
  ~PhPinNode() override;

  PhSharedRef<PhDeviceResource> device() const;
  void setDevice(PhSharedRef<PhDeviceResource> device);

  // The device's pins, "number\tlabel" per line (options_method).
  std::string getPinListStr() const;
  // Only those with a PWM generator.
  std::string getPwmPinListStr() const;

protected:
  void onLoad() override;
  void onUnload() override;

  // The device's pin access, for onStart(). Null -- and said so in the log --
  // without a device, or with one that has no pins.
  std::shared_ptr<PhPinAccess> findAccess() const;
};
