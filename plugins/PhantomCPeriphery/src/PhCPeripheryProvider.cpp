#include "PhCPeripheryProvider.hpp"

extern "C" {
#include "gpio.h"
#include "i2c.h"
#include "pwm.h"
#include "spi.h"
}

#include <cstdint>

namespace {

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

class CPeripheryGpioLine : public PhGpioLine {
public:
  explicit CPeripheryGpioLine(gpio_t *gpio) : _gpio(gpio) {}
  ~CPeripheryGpioLine() override {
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

class CPeripheryPwmChannel : public PhPwmChannel {
public:
  explicit CPeripheryPwmChannel(pwm_t *pwm) : _pwm(pwm) {}
  ~CPeripheryPwmChannel() override {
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

class CPeripheryI2cBus : public PhI2cBus {
public:
  explicit CPeripheryI2cBus(i2c_t *i2c) : _i2c(i2c) {}
  ~CPeripheryI2cBus() override {
    if (_i2c) {
      i2c_close(_i2c);
      i2c_free(_i2c);
    }
  }
  bool transfer(int address, const std::string &tx, std::string &rx,
                size_t readLength) override {
    if (!_i2c)
      return false;
    struct i2c_msg msgs[2];
    size_t count = 0;
    if (!tx.empty()) {
      msgs[count].addr = static_cast<uint16_t>(address);
      msgs[count].flags = 0;
      msgs[count].len = static_cast<uint16_t>(tx.size());
      msgs[count].buf =
          reinterpret_cast<uint8_t *>(const_cast<char *>(tx.data()));
      ++count;
    }
    if (readLength > 0) {
      rx.assign(readLength, '\0');
      msgs[count].addr = static_cast<uint16_t>(address);
      msgs[count].flags = I2C_M_RD;
      msgs[count].len = static_cast<uint16_t>(readLength);
      msgs[count].buf = reinterpret_cast<uint8_t *>(rx.data());
      ++count;
    } else {
      rx.clear();
    }
    if (count == 0)
      return true;
    return i2c_transfer(_i2c, msgs, count) == 0;
  }

private:
  i2c_t *_i2c;
};

class CPeripherySpiBus : public PhSpiBus {
public:
  explicit CPeripherySpiBus(spi_t *spi) : _spi(spi) {}
  ~CPeripherySpiBus() override {
    if (_spi) {
      spi_close(_spi);
      spi_free(_spi);
    }
  }
  bool transfer(const std::string &tx, std::string &rx) override {
    if (!_spi)
      return false;
    rx.assign(tx.size(), '\0');
    if (tx.empty())
      return true;
    return spi_transfer(_spi, reinterpret_cast<const uint8_t *>(tx.data()),
                        reinterpret_cast<uint8_t *>(rx.data()), tx.size()) == 0;
  }

private:
  spi_t *_spi;
};

} // namespace

PhCPeripheryProvider::PhCPeripheryProvider(Config config)
    : _config(std::move(config)) {}

std::vector<PhPeripheralDeviceInfo> PhCPeripheryProvider::listDevices() const {
  return {_config.device};
}

std::unique_ptr<PhGpioLine>
PhCPeripheryProvider::openGpio(const std::string &device, int pin,
                               const PhGpioConfig &config) {
  if (device != _config.device.id)
    return nullptr;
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

  if (gpio_open_advanced(gpio, _config.gpiochip.c_str(),
                         static_cast<unsigned int>(pin), &cfg) < 0) {
    gpio_free(gpio);
    return nullptr;
  }
  return std::make_unique<CPeripheryGpioLine>(gpio);
}

std::unique_ptr<PhPwmChannel>
PhCPeripheryProvider::openPwm(const std::string &device, int pin,
                              const PhPwmConfig &config) {
  if (device != _config.device.id)
    return nullptr;
  auto it = _config.pwmChannels.find(pin);
  if (it == _config.pwmChannels.end())
    return nullptr; // not a PWM-capable line on this board

  pwm_t *pwm = pwm_new();
  if (!pwm)
    return nullptr;
  if (pwm_open(pwm, _config.pwmchip, static_cast<unsigned int>(it->second)) <
      0) {
    pwm_free(pwm);
    return nullptr;
  }
  pwm_set_frequency(pwm, static_cast<double>(config.frequencyHz));
  pwm_set_duty_cycle(pwm, config.duty);
  return std::make_unique<CPeripheryPwmChannel>(pwm);
}

std::unique_ptr<PhI2cBus>
PhCPeripheryProvider::openI2c(const std::string &device,
                              const PhI2cConfig &config) {
  if (device != _config.device.id)
    return nullptr;
  const std::string path = "/dev/i2c-" + std::to_string(config.bus);
  i2c_t *i2c = i2c_new();
  if (!i2c)
    return nullptr;
  if (i2c_open(i2c, path.c_str()) < 0) {
    i2c_free(i2c);
    return nullptr;
  }
  return std::make_unique<CPeripheryI2cBus>(i2c);
}

std::unique_ptr<PhSpiBus>
PhCPeripheryProvider::openSpi(const std::string &device,
                              const PhSpiConfig &config) {
  if (device != _config.device.id)
    return nullptr;
  const std::string path = "/dev/spidev" + std::to_string(config.bus) + "." +
                           std::to_string(config.cs);
  spi_t *spi = spi_new();
  if (!spi)
    return nullptr;
  if (spi_open(spi, path.c_str(), static_cast<unsigned int>(config.mode),
               static_cast<uint32_t>(config.speedHz)) < 0) {
    spi_free(spi);
    return nullptr;
  }
  return std::make_unique<CPeripherySpiBus>(spi);
}
