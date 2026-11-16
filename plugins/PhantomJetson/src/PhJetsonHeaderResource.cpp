#include "PhJetsonHeaderResource.hpp"

#include <reflection/PhReflection.hpp>

#include <cstdlib>

namespace {

// Jetson 40-pin header (Orin family default). Each row is { physical pin,
// gpiochip line offset, PWM channel or -1 }. The line offsets are the tegra234
// main-gpiochip numbers for the header's default-GPIO pins and MUST be checked
// with `gpioinfo` per module — they are NOT the Raspberry Pi BCM numbers even
// though the connector is pin-compatible. Two pins expose hardware PWM on the
// Orin carrier (physical 32 and 33) when the corresponding pinmux is enabled.
struct HeaderPin {
  int physical;
  int line;
  int pwmChannel;
};

// Orin-family default line offsets (verify per model). Pins not broken out as
// simple GPIO on the default pinmux are omitted.
constexpr HeaderPin kHeader[] = {
    {7, 144, -1},  {11, 112, -1}, {12, 50, -1},  {13, 122, -1}, {15, 85, -1},
    {16, 126, -1}, {18, 118, -1}, {19, 135, -1}, {21, 134, -1}, {22, 123, -1},
    {23, 133, -1}, {24, 136, -1}, {26, 137, -1}, {29, 105, -1}, {31, 106, -1},
    {32, 41, 0},   {33, 43, 1},   {35, 53, -1},  {36, 113, -1}, {37, 124, -1},
    {38, 52, -1},  {40, 51, -1},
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
    pin.number = p.line;
    pin.physical = p.physical;
    pin.label = "Pin" + std::to_string(p.physical);
    pin.supportsPwm = (p.pwmChannel >= 0);
    config.pins.push_back(pin);
    if (p.pwmChannel >= 0)
      config.pwmChannels[p.line] = p.pwmChannel;
  }
  return config;
}

} // namespace

PhJetsonHeaderResource::PhJetsonHeaderResource()
    : PhCPeripheryHeaderResource(makeConfig()) {}

PH_REGISTRATION {
  PhType<PhJetsonHeaderResource>("JetsonHeaderResource")
      .module("Jetson")
      .constructor<>()
      .base_class<PhPinHeaderResource>()
      .type_meta(PhMeta::Category, "Device");
}
