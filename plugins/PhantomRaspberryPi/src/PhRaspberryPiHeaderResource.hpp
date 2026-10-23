#pragma once

#include "PhCPeripheryHeaderResource.hpp"

// The Raspberry Pi 40-pin header as a device asset (New Asset > Device). All
// device access is the shared Linux c-periphery implementation; this only
// supplies the pin map and the PWM channel assignment. Pins are addressed by
// BCM number, which equals the gpiochip line offset (gpiochip0 /
// "pinctrl-rp1" on a Pi 5).
//
// Overridable via environment:
//   PH_GPIOCHIP  device path for GPIO lines (default "/dev/gpiochip0")
//   PH_PWMCHIP   sysfs pwmchip index for PWM   (default 0)
class PhRaspberryPiHeaderResource : public PhCPeripheryHeaderResource {
public:
  PhRaspberryPiHeaderResource();
};
