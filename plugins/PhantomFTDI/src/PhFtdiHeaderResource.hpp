#pragma once

#include <resource/device/PhPinHeaderResource.hpp>

#include <memory>
#include <mutex>
#include <string>

class PhFtdiProvider;

// An FTDI cable or breakout as a pin header device (New Asset > Device): its
// GPIO lines, and on MPSSE parts its SPI and I2C. One asset per cable; which
// cable is the one setting of its own.
class PhFtdiHeaderResource : public PhPinHeaderResource {
public:
  PhFtdiHeaderResource();
  ~PhFtdiHeaderResource() override;

  // The part, by its id (the EEPROM serial, or "usb:bus:address"). Empty
  // takes the first one attached.
  std::string getDevice() const;
  void setDevice(const std::string &id);
  // "id\tname" per attached part, for the property's dropdown.
  std::string getDeviceListStr() const;

protected:
  std::vector<PhPinInfo> pinMap() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config) override;
  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config) override;

  void onEnable() override;

private:
  // The part these settings name now, as an id the provider knows; empty when
  // none is attached.
  std::string resolved() const;

  std::shared_ptr<PhFtdiProvider> _provider;
  mutable std::mutex _mutex;
  std::string _device;
};
