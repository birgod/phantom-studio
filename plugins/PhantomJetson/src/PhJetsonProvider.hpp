#pragma once

#include "PhCPeripheryProvider.hpp"

// NVIDIA Jetson 40-pin header backend. Shares the Linux c-periphery device
// implementation with the Raspberry Pi plugin; only the board identity and pin
// map differ.
//
// IMPORTANT: the Jetson 40-pin header is physically Raspberry-Pi-compatible, but
// the character-device line offsets and the main gpiochip differ per Jetson
// model (Orin Nano/NX, Xavier NX, Nano). The default map below targets the Orin
// family and MUST be verified against `gpioinfo` on the target module; override
// the chip with PH_GPIOCHIP and adjust the table in PhJetsonProvider.cpp as
// needed.
class PhJetsonProvider : public PhCPeripheryProvider {
public:
  PhJetsonProvider();
  std::string name() const override;
};
