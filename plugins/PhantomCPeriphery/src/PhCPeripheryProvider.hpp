#pragma once

#include <PhPeripheralProvider.hpp>
#include <map>
#include <string>

// This base lives in the PhantomCPeriphery plugin and is subclassed by the
// board plugins (Raspberry Pi, Jetson) across the shared-library boundary, so
// its symbols must be exported explicitly. (Linux-only; the plugin never builds
// elsewhere.)
#if defined(__GNUC__)
#define PH_CPERIPHERY_API __attribute__((visibility("default")))
#else
#define PH_CPERIPHERY_API
#endif

// Reusable Linux peripheral backend built on c-periphery (MIT): GPIO via the
// character device (/dev/gpiochip*), PWM via sysfs, I2C via /dev/i2c-*, SPI via
// /dev/spidev*. Device access is identical across Linux single-board computers,
// so board-specific plugins (Raspberry Pi, Jetson) subclass this and only supply
// name() and a Config (gpiochip path, pin map, PWM channel map). No LGPL
// libgpiod dependency — c-periphery is vendored and statically linked here.
class PH_CPERIPHERY_API PhCPeripheryProvider : public PhPeripheralProvider {
public:
  struct Config {
    std::string gpiochip = "/dev/gpiochip0";
    unsigned int pwmchip = 0;
    PhBoardInfo board;             // pin map published to the editor
    std::map<int, int> pwmChannels; // logical pin -> sysfs PWM channel
  };

  explicit PhCPeripheryProvider(Config config);

  PhBoardInfo board() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override;
  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config) override;
  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config) override;

  // name() stays pure virtual — the board plugin provides it.

protected:
  Config _config;
};
