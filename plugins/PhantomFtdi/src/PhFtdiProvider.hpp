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
// a Raspberry Pi runs against an FT232H by changing the active provider and
// the pin numbers, and nothing else.
//
// PWM is not offered: the part has no PWM generator, and the base class already
// says so by returning nullptr.
//
// ⚠️ PhPeripheralServer keeps one provider active, on the reasoning that a
// machine has one pin header. A USB cable is a second one, so on a Pi with an
// FT232H plugged in the two are both registered and the active one is chosen
// -- registering does not take the board away from a running graph, but only
// one of them answers at a time.
class PhFtdiProvider : public PhPeripheralProvider {
public:
  static constexpr const char *kName = "ftdi";

  PhFtdiProvider();
  ~PhFtdiProvider() override;

  std::string name() const override;
  PhBoardInfo board() const override;

  // `pin` is channel * 16 + bit (PhFtdi.hpp). A channel is opened the first
  // time something on it is claimed and closed when the last claim goes, so an
  // idle Phantom does not hold the device away from other software.
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  // `config.bus` is the channel; `config.cs` picks AD3..AD7.
  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config) override;
  // `config.bus` is the channel. SCL on AD0, SDA on AD1 tied to AD2.
  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config) override;

  // What the scan found, and which of them is being driven.
  std::vector<PhFtdiDeviceInfo> devices() const;
  PhFtdiDeviceInfo selectedDevice() const;

  // Look again. ⚠️ Enumeration opens every FTDI device on the bus for long
  // enough to read its strings, so this is done once at startup and then only
  // when asked -- the same discipline the MFRC522 probe needs for the SPI bus.
  void rescan();

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
