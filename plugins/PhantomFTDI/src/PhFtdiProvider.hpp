#pragma once

#include <device/pin/PhPinHandles.hpp>
#include "PhFtdi.hpp"

#include <memory>
#include <vector>

// The FTDI parts on this machine: which are attached, and their channels
// opened as GPIO lines and SPI / I2C buses. What the header device
// (PhFtdiHeaderResource) asks; one instance is shared by every such device, so
// two assets naming one cable open its channels once.
//
// Everything a board offers -- GPIO, SPI, I2C -- an MPSSE part offers too,
// over USB instead of over a header, so it is a pin header like any other. A
// graph written against a Raspberry Pi runs against an FT232H by naming the
// device and the pins, and nothing else. PWM is not offered: the part has no
// PWM generator.
//
// **Every attached part is a device.** A rack with three FT232H cables is three
// pin headers, each with its own AD0, and the id (the EEPROM serial, or the USB
// bus address when the part was programmed without one) is what tells them
// apart.
class PhFtdiProvider {
public:
  PhFtdiProvider();
  ~PhFtdiProvider();

  // The instance every header device shares; made on first ask, gone with the
  // last device that holds it.
  static std::shared_ptr<PhFtdiProvider> shared();

  // What the scan found, in FTDI's own terms.
  std::vector<PhFtdiDeviceInfo> devices() const;

  // The pins the part `device` names brings out; empty when it is not
  // attached.
  std::vector<PhPinInfo> pinMap(const std::string &device) const;

  // `pin` is channel * 16 + bit (PhFtdi.hpp). A channel is opened the first
  // time something on it is claimed and closed when the last claim goes, so an
  // idle Phantom does not hold the device away from other software.
  std::unique_ptr<PhGpioLine> openGpio(const std::string &device, int pin,
                                       const PhGpioConfig &config);
  // `config.bus` is the channel; `config.cs` picks AD3..AD7.
  std::unique_ptr<PhSpiBus> openSpi(const std::string &device,
                                    const PhSpiConfig &config);
  // `config.bus` is the channel. SCL on AD0, SDA on AD1 tied to AD2.
  std::unique_ptr<PhI2cBus> openI2c(const std::string &device,
                                    const PhI2cConfig &config);

  // Look again. ⚠️ Enumeration opens every FTDI device on the bus for long
  // enough to read its strings, so this is done once at first use and then
  // only when asked -- when a device names a part the last scan did not see.
  void rescan();

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
