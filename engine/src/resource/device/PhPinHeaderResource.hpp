#pragma once

#include "device/pin/PhPin.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <functional>
#include <memory>
#include <vector>

class PhGpioLine;
class PhPwmChannel;
class PhAnalogInput;
class PhI2cBus;
class PhSpiBus;

// A pin header as a device asset: a board's own 40-pin header, a USB GPIO /
// SPI / I2C adapter, an I/O expander. Everything every header needs is here,
// written once; a plugin derives a type per kind of header with that header's
// settings as properties (which cable, which gpiochip) and implements only the
// pin map and the open* calls.
//
// What it offers:
//   "Pins"  service (PhPinAccess): the pin map, and claims on lines and buses
//
// The claims are kept here, with what each asked for; the handles behind them
// are opened through the derived type. pinsChanged() drops the handles and
// keeps the claims, so a header retargeted while in use reopens each claim on
// its next use. A header that stops being used (the last user lets go) drops
// both: nothing is left driving a pin nobody is looking at.
class PH_API PhPinHeaderResource : public PhDeviceResource {
public:
  // The claims and their handles. Public so the registry closeAll() walks can
  // hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPinHeaderResource();
  ~PhPinHeaderResource() override;

  // The header's pins, one "number\tlabel" per line, for a pin property's
  // choices (PhMeta::OptionsMethod) -- the nodes ask through here.
  std::string pinOptions() const;

  // Drop the handles of every live header `which` picks. A plugin calls this
  // from finalize() for its own types: the handles are the plugin's objects,
  // and its code is unmapped right after.
  static void closeAll(const std::function<bool(PhPinHeaderResource &)> &which);

protected:
  // The pins this header has, as its settings name it. Empty when it is not
  // there (the cable unplugged). Called from any thread.
  virtual std::vector<PhPinInfo> pinMap() const = 0;

  // Open one handle. Null when the header cannot (no such pin, no PWM on it,
  // the cable gone). Called from whichever thread uses the claim, one call at a
  // time per header.
  virtual std::unique_ptr<PhGpioLine> openGpio(int pin,
                                               const PhGpioConfig &config) = 0;
  virtual std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                                const PhPwmConfig &config);
  virtual std::unique_ptr<PhAnalogInput> openAnalog(int pin);
  virtual std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config);
  virtual std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config);

  // The settings changed: close every handle, keeping the claims. Call from a
  // property setter.
  void pinsChanged();

  // Close every handle and forget every claim. A derived type's destructor
  // calls this first, since the handles are its objects.
  void closePins();

  void onEnable() override;
  void onDisable() override;
};
