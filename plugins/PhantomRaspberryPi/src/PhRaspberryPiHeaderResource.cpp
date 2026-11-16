#include "PhRaspberryPiHeaderResource.hpp"

#include <reflection/PhReflection.hpp>

#include <cstdlib>

namespace {

// The Raspberry Pi 40-pin header. Each row is { physical pin, BCM number, PWM
// channel or -1 }. BCM number is the gpiochip line offset. The four
// hardware-PWM lines map to sysfs pwmchip channels; the exact channel and
// whether PWM is usable depends on the active device-tree overlay (e.g.
// dtoverlay=pwm-2chan), so treat the channel numbers as a sensible default,
// adjustable per board.
struct HeaderPin {
  int physical;
  int bcm;
  int pwmChannel;
};

constexpr HeaderPin kHeader[] = {
    {3, 2, -1},   {5, 3, -1},   {7, 4, -1},   {8, 14, -1},  {10, 15, -1},
    {11, 17, -1}, {12, 18, 2},  {13, 27, -1}, {15, 22, -1}, {16, 23, -1},
    {18, 24, -1}, {19, 10, -1}, {21, 9, -1},  {22, 25, -1}, {23, 11, -1},
    {24, 8, -1},  {26, 7, -1},  {27, 0, -1},  {28, 1, -1},  {29, 5, -1},
    {31, 6, -1},  {32, 12, 0},  {33, 13, 1},  {35, 19, 3},  {36, 16, -1},
    {37, 26, -1}, {38, 20, -1}, {40, 21, -1},
};

std::string envOr(const char *name, const char *fallback) {
  const char *value = std::getenv(name);
  return value ? std::string(value) : std::string(fallback);
}

PhCPeripheryHeaderResource::Config makeConfig() {
  PhCPeripheryHeaderResource::Config config;
  config.gpiochip = envOr("PH_GPIOCHIP", "/dev/gpiochip0");
  config.pwmchip = static_cast<unsigned int>(
      std::strtoul(envOr("PH_PWMCHIP", "0").c_str(), nullptr, 10));

  for (const HeaderPin &p : kHeader) {
    PhPinInfo pin;
    pin.number = p.bcm;
    pin.physical = p.physical;
    pin.label = "GPIO" + std::to_string(p.bcm);
    pin.supportsPwm = (p.pwmChannel >= 0);
    config.pins.push_back(pin);
    if (p.pwmChannel >= 0)
      config.pwmChannels[p.bcm] = p.pwmChannel;
  }
  return config;
}

} // namespace

PhRaspberryPiHeaderResource::PhRaspberryPiHeaderResource()
    : PhCPeripheryHeaderResource(makeConfig()) {}

PH_REGISTRATION {
  PhType<PhRaspberryPiHeaderResource>("RaspberryPiHeaderResource")
      .module("RaspberryPi")
      .constructor<>()
      .base_class<PhPinHeaderResource>()
      .type_meta(PhMeta::Category, "Device");
}
