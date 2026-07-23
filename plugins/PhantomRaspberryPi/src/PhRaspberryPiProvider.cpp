#include "PhRaspberryPiProvider.hpp"

extern "C" {
#include "gpio.h"
#include "pwm.h"
}

#include <cstdlib>

namespace {

// The Raspberry Pi 40-pin header. Each row is { physical pin, BCM number, PWM
// channel or -1 }. BCM number is the gpiochip line offset. The four hardware-PWM
// lines map to sysfs pwmchip channels; the exact channel and whether PWM is
// usable depends on the active device-tree overlay (e.g. dtoverlay=pwm-2chan),
// so treat the channel numbers as a sensible default, adjustable per board.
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

int pwmChannelFor(int bcm) {
  for (const HeaderPin &p : kHeader)
    if (p.bcm == bcm)
      return p.pwmChannel;
  return -1;
}

gpio_direction_t toDirection(const PhGpioConfig &config) {
  if (config.direction == PhPinDirection::Input)
    return GPIO_DIR_IN;
  return config.initialLevel ? GPIO_DIR_OUT_HIGH : GPIO_DIR_OUT_LOW;
}

gpio_bias_t toBias(PhPinPull pull) {
  switch (pull) {
  case PhPinPull::Up:
    return GPIO_BIAS_PULL_UP;
  case PhPinPull::Down:
    return GPIO_BIAS_PULL_DOWN;
  case PhPinPull::None:
    break;
  }
  return GPIO_BIAS_DEFAULT;
}

gpio_drive_t toDrive(PhPinDrive drive) {
  switch (drive) {
  case PhPinDrive::OpenDrain:
    return GPIO_DRIVE_OPEN_DRAIN;
  case PhPinDrive::OpenSource:
    return GPIO_DRIVE_OPEN_SOURCE;
  case PhPinDrive::PushPull:
    break;
  }
  return GPIO_DRIVE_DEFAULT;
}

// RAII wrapper over a c-periphery gpio_t handle.
class RpiGpioLine : public PhGpioLine {
public:
  explicit RpiGpioLine(gpio_t *gpio) : _gpio(gpio) {}
  ~RpiGpioLine() override {
    if (_gpio) {
      gpio_close(_gpio);
      gpio_free(_gpio);
    }
  }

  bool write(bool level) override {
    return _gpio && gpio_write(_gpio, level) == 0;
  }
  bool read(bool &level) override {
    return _gpio && gpio_read(_gpio, &level) == 0;
  }

private:
  gpio_t *_gpio;
};

// RAII wrapper over a c-periphery pwm_t handle.
class RpiPwmChannel : public PhPwmChannel {
public:
  explicit RpiPwmChannel(pwm_t *pwm) : _pwm(pwm) {}
  ~RpiPwmChannel() override {
    if (_pwm) {
      pwm_close(_pwm);
      pwm_free(_pwm);
    }
  }

  bool setDuty(float duty) override {
    return _pwm && pwm_set_duty_cycle(_pwm, duty) == 0;
  }
  bool setFrequency(int frequencyHz) override {
    return _pwm &&
           pwm_set_frequency(_pwm, static_cast<double>(frequencyHz)) == 0;
  }
  bool enable(bool on) override {
    return _pwm && pwm_set_enabled(_pwm, on) == 0;
  }

private:
  pwm_t *_pwm;
};

std::string envOr(const char *name, const char *fallback) {
  const char *value = std::getenv(name);
  return value ? std::string(value) : std::string(fallback);
}

} // namespace

PhRaspberryPiProvider::PhRaspberryPiProvider()
    : _gpiochip(envOr("PH_GPIOCHIP", "/dev/gpiochip0")),
      _pwmchip(static_cast<unsigned int>(
          std::strtoul(envOr("PH_PWMCHIP", "0").c_str(), nullptr, 10))) {}

std::string PhRaspberryPiProvider::name() const { return "raspberrypi"; }

PhBoardInfo PhRaspberryPiProvider::board() const {
  PhBoardInfo info;
  info.model = "Raspberry Pi (40-pin header)";
  for (const HeaderPin &p : kHeader) {
    PhPinInfo pin;
    pin.number = p.bcm;
    pin.physical = p.physical;
    pin.label = "GPIO" + std::to_string(p.bcm);
    pin.supportsPwm = (p.pwmChannel >= 0);
    info.pins.push_back(pin);
  }
  return info;
}

std::unique_ptr<PhGpioLine>
PhRaspberryPiProvider::openGpio(int pin, const PhGpioConfig &config) {
  gpio_t *gpio = gpio_new();
  if (!gpio)
    return nullptr;

  gpio_config_t cfg{};
  cfg.direction = toDirection(config);
  cfg.edge = GPIO_EDGE_NONE;
  cfg.bias = toBias(config.pull);
  cfg.drive = toDrive(config.drive);
  cfg.inverted = false;
  cfg.label = "PhantomStudio";

  if (gpio_open_advanced(gpio, _gpiochip.c_str(),
                         static_cast<unsigned int>(pin), &cfg) < 0) {
    gpio_free(gpio);
    return nullptr;
  }
  return std::make_unique<RpiGpioLine>(gpio);
}

std::unique_ptr<PhPwmChannel>
PhRaspberryPiProvider::openPwm(int pin, const PhPwmConfig &config) {
  const int channel = pwmChannelFor(pin);
  if (channel < 0)
    return nullptr; // not a PWM-capable line

  pwm_t *pwm = pwm_new();
  if (!pwm)
    return nullptr;

  if (pwm_open(pwm, _pwmchip, static_cast<unsigned int>(channel)) < 0) {
    pwm_free(pwm);
    return nullptr;
  }
  pwm_set_frequency(pwm, static_cast<double>(config.frequencyHz));
  pwm_set_duty_cycle(pwm, config.duty);
  return std::make_unique<RpiPwmChannel>(pwm);
}
