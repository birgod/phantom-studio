#pragma once

#include "device/hid/PhHidAccess.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>

// A USB or Bluetooth device a person works -- a jog wheel, a space mouse,
// pedals, a box of buttons, a joystick -- that no asset of its own is for, as
// a "Values" sensor (PhValuesFrame): its sticks, wheels and buttons by the
// names its own description gives them (PhHidReport). Read by a Values Sensor
// node, recorded and played again as any sensor is.
//
// A sample is told when something on it changed. It is open beside whatever
// else reads it. Keyboards are left out: what is typed is not for others.
class PH_API PhHidDeviceResource : public PhDeviceResource {
public:
  // Opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhHidDeviceResource();
  ~PhHidDeviceResource() override;

  // PhHidAccess::Info::id of the one that is meant.
  std::string device() const;
  void setDevice(const std::string &id);
  // What is plugged in, for the property panel.
  std::string deviceOptions() const;

  // From 0 or -1 to 1, a hat in degrees; otherwise as the device counts.
  bool scaled() const;
  void setScaled(bool scaled);

  // What its values are called, comma separated: empty until it was open once.
  std::string valueNames() const;

protected:
  // Virtual so a test can have a device.
  virtual std::unique_ptr<PhHidAccess::Link> openLink(const std::string &id,
                                                      std::string &why);

  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
