#pragma once

#include <resource/device/PhPinHeaderResource.hpp>

#include <map>
#include <string>
#include <vector>

// This base lives in the PhantomCPeriphery plugin and is subclassed by the
// board plugins (Raspberry Pi, Jetson) across the shared-library boundary, so
// its symbols must be exported explicitly. (Linux-only; the plugin never builds
// elsewhere.)
#if defined(__GNUC__)
#define PH_CPERIPHERY_API __attribute__((visibility("default")))
#else
#define PH_CPERIPHERY_API
#endif

// A Linux single-board computer's own pin header as a device asset, built on
// c-periphery (MIT): GPIO via the character device (/dev/gpiochip*), PWM via
// sysfs, I2C via /dev/i2c-*, SPI via /dev/spidev*. Device access is identical
// across boards, so the board plugins (Raspberry Pi, Jetson) derive a header
// type from this and only supply a Config (gpiochip path, pin map, PWM channel
// map). No LGPL libgpiod dependency -- c-periphery is vendored and statically
// linked here.
//
// A board has the pins it has, so there is nothing to choose: one asset is the
// board's header.
class PH_CPERIPHERY_API PhCPeripheryHeaderResource
    : public PhPinHeaderResource {
public:
  struct Config {
    std::string gpiochip = "/dev/gpiochip0";
    unsigned int pwmchip = 0;
    std::vector<PhPinInfo> pins;    // the pin map, for the editor
    std::map<int, int> pwmChannels; // logical pin -> sysfs PWM channel
  };

  explicit PhCPeripheryHeaderResource(Config config);
  ~PhCPeripheryHeaderResource() override;

protected:
  std::vector<PhPinInfo> pinMap() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override;
  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config) override;
  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config) override;

  Config _config;
};
