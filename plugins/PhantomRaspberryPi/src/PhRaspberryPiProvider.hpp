#pragma once

#include "PhCPeripheryProvider.hpp"

// Raspberry Pi 40-pin header backend. All device access is the shared Linux
// c-periphery implementation; this only supplies the board identity, the pin map
// and the PWM channel assignment. Pins are addressed by BCM number, which equals
// the gpiochip line offset (gpiochip0 / "pinctrl-rp1" on a Pi 5).
//
// Overridable via environment:
//   PH_GPIOCHIP  device path for GPIO lines (default "/dev/gpiochip0")
//   PH_PWMCHIP   sysfs pwmchip index for PWM   (default 0)
class PhRaspberryPiProvider : public PhCPeripheryProvider {
public:
  PhRaspberryPiProvider();
  std::string name() const override;
};
