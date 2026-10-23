#pragma once

#include "PhCPeripheryHeaderResource.hpp"

// The NVIDIA Jetson 40-pin header as a device asset (New Asset > Device).
// Shares the Linux c-periphery device implementation with the Raspberry Pi
// plugin; only the pin map differs.
//
// IMPORTANT: the Jetson 40-pin header is physically Raspberry-Pi-compatible, but
// the character-device line offsets and the main gpiochip differ per Jetson
// model (Orin Nano/NX, Xavier NX, Nano). The default map below targets the Orin
// family and MUST be verified against `gpioinfo` on the target module; override
// the chip with PH_GPIOCHIP and adjust the table in PhJetsonHeaderResource.cpp
// as needed.
class PhJetsonHeaderResource : public PhCPeripheryHeaderResource {
public:
  PhJetsonHeaderResource();
};
