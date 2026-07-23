#pragma once

#include <PhPeripheralProvider.hpp>
#include <string>

// Peripheral backend for the Raspberry Pi 40-pin header, built on c-periphery
// (MIT): GPIO via the character device (/dev/gpiochip*), PWM via sysfs. Pins are
// addressed by BCM number, which equals the line offset on the header's gpiochip
// (gpiochip0 / "pinctrl-rp1" on a Pi 5, gpiochip0 on earlier boards).
//
// Overridable via environment:
//   PH_GPIOCHIP  device path for GPIO lines (default "/dev/gpiochip0")
//   PH_PWMCHIP   sysfs pwmchip index for PWM   (default 0)
class PhRaspberryPiProvider : public PhPeripheralProvider {
public:
  PhRaspberryPiProvider();

  std::string name() const override;
  PhBoardInfo board() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override;

private:
  std::string _gpiochip;   // e.g. "/dev/gpiochip0"
  unsigned int _pwmchip;   // sysfs pwmchip index
};
