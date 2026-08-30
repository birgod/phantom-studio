#pragma once

#include "PhFtdi.hpp"
#include <PhPeripheralProvider.hpp>
#include <memory>
#include <vector>

// An FTDI cable or breakout as a pin header.
//
// Everything a board plugin offers -- GPIO, SPI, I2C -- an MPSSE part offers
// too, over USB instead of over a header, so it belongs behind the same
// provider rather than behind an interface of its own. A graph written against
// a Raspberry Pi runs against an FT232H by naming the device and the pins, and
// nothing else.
//
// PWM is not offered: the part has no PWM generator, and the base class already
// says so by returning nullptr.
//
// **Every attached part is a device.** A rack with three FT232H cables is three
// pin headers, each with its own AD0, and the id (the EEPROM serial, or the USB
// bus address when the part was programmed without one) is what tells them
// apart. Nothing here chooses one of them -- the node names the one it drives.
class PhFtdiProvider : public PhPeripheralProvider {
public:
  static constexpr const char *kName = "ftdi";

  PhFtdiProvider();
  ~PhFtdiProvider() override;

  std::string name() const override;
  std::vector<PhPeripheralDeviceInfo> listDevices() const override;

  // `pin` is channel * 16 + bit (PhFtdi.hpp). A channel is opened the first
  // time something on it is claimed and closed when the last claim goes, so an
  // idle Phantom does not hold the device away from other software.
  std::unique_ptr<PhGpioLine> openGpio(const std::string &device, int pin,
                                       const PhGpioConfig &config) override;
  // `config.bus` is the channel; `config.cs` picks AD3..AD7.
  std::unique_ptr<PhSpiBus> openSpi(const std::string &device,
                                    const PhSpiConfig &config) override;
  // `config.bus` is the channel. SCL on AD0, SDA on AD1 tied to AD2.
  std::unique_ptr<PhI2cBus> openI2c(const std::string &device,
                                    const PhI2cConfig &config) override;

  // What the scan found, in FTDI's own terms.
  std::vector<PhFtdiDeviceInfo> devices() const;

  // Look again. ⚠️ Enumeration opens every FTDI device on the bus for long
  // enough to read its strings, so this is done once at startup and then only
  // when asked -- the same discipline the MFRC522 probe needs for the SPI bus.
  void rescan();

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
