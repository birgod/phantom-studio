#include "PhMockPeripheralProvider.hpp"
#include <map>
#include <mutex>
#include <utility>

// Pin state shared by every handle a provider instance hands out. GPIO is
// loopback (a write is seen by a later read) and setPinLevel() injects input
// transitions for testing; PWM records the last duty so tests can assert it.
struct PhMockPeripheralProvider::State {
  mutable std::mutex mutex;
  std::map<int, bool> gpio;
  std::map<int, float> pwm;
};

namespace {

// A Raspberry-Pi-like 40-pin header: BCM 0..27 exposed as GPIO, with the four
// hardware-PWM-capable lines flagged. Enough for the editor pin dropdown and
// for validating pins without a real board attached.
PhPeripheralDeviceInfo makeMockDevice() {
  PhPeripheralDeviceInfo info;
  info.id = PhMockPeripheralProvider::kDeviceId;
  info.name = "Mock Board";
  for (int bcm = 0; bcm <= 27; ++bcm) {
    PhPinInfo pin;
    pin.number = bcm;
    pin.physical = -1; // header position not modeled for the mock
    pin.label = "GPIO" + std::to_string(bcm);
    pin.supportsPwm = (bcm == 12 || bcm == 13 || bcm == 18 || bcm == 19);
    info.pins.push_back(pin);
  }
  return info;
}

class MockGpioLine : public PhGpioLine {
public:
  MockGpioLine(std::shared_ptr<PhMockPeripheralProvider::State> state, int pin)
      : _state(std::move(state)), _pin(pin) {}

  bool write(bool level) override {
    std::lock_guard<std::mutex> lock(_state->mutex);
    _state->gpio[_pin] = level;
    return true;
  }
  bool read(bool &level) override {
    std::lock_guard<std::mutex> lock(_state->mutex);
    level = _state->gpio[_pin];
    return true;
  }

private:
  std::shared_ptr<PhMockPeripheralProvider::State> _state;
  int _pin;
};

class MockPwmChannel : public PhPwmChannel {
public:
  MockPwmChannel(std::shared_ptr<PhMockPeripheralProvider::State> state,
                 int pin, const PhPwmConfig &config)
      : _state(std::move(state)), _pin(pin), _frequencyHz(config.frequencyHz) {
    setDuty(config.duty);
  }

  bool setDuty(float duty) override {
    std::lock_guard<std::mutex> lock(_state->mutex);
    _state->pwm[_pin] = duty;
    return true;
  }
  bool setFrequency(int frequencyHz) override {
    _frequencyHz = frequencyHz;
    return true;
  }
  bool enable(bool on) override {
    _enabled = on;
    return true;
  }

private:
  std::shared_ptr<PhMockPeripheralProvider::State> _state;
  int _pin;
  int _frequencyHz = 1000;
  bool _enabled = false;
};

// Register loopback: a write to an address is remembered and returned by a
// later read, so a test can verify a round trip without a real device.
class MockI2cBus : public PhI2cBus {
public:
  bool transfer(int address, const std::string &tx, std::string &rx,
                size_t readLength) override {
    if (!tx.empty())
      _store[address] = tx;
    if (readLength == 0) {
      rx.clear();
      return true;
    }
    const std::string &stored = _store[address];
    rx.assign(readLength, '\0');
    for (size_t i = 0; i < readLength && i < stored.size(); ++i)
      rx[i] = stored[i];
    return true;
  }

private:
  std::map<int, std::string> _store;
};

// Full-duplex echo: MISO returns the MOSI bytes (common loopback stand-in).
class MockSpiBus : public PhSpiBus {
public:
  bool transfer(const std::string &tx, std::string &rx) override {
    rx = tx;
    return true;
  }
};

} // namespace

PhMockPeripheralProvider::PhMockPeripheralProvider(std::string name)
    : _name(std::move(name)), _state(std::make_shared<State>()) {}
PhMockPeripheralProvider::~PhMockPeripheralProvider() = default;

std::string PhMockPeripheralProvider::name() const { return _name; }

std::vector<PhPeripheralDeviceInfo>
PhMockPeripheralProvider::listDevices() const {
  return {makeMockDevice()};
}

std::unique_ptr<PhGpioLine>
PhMockPeripheralProvider::openGpio(const std::string &device, int pin,
                                   const PhGpioConfig &config) {
  if (device != kDeviceId)
    return nullptr;
  // Only an output seeds the line; an input keeps whatever level was injected.
  if (config.direction == PhPinDirection::Output) {
    std::lock_guard<std::mutex> lock(_state->mutex);
    _state->gpio[pin] = config.initialLevel;
  }
  return std::make_unique<MockGpioLine>(_state, pin);
}

std::unique_ptr<PhPwmChannel>
PhMockPeripheralProvider::openPwm(const std::string &device, int pin,
                                  const PhPwmConfig &config) {
  if (device != kDeviceId)
    return nullptr;
  return std::make_unique<MockPwmChannel>(_state, pin, config);
}

void PhMockPeripheralProvider::setPinLevel(int pin, bool level) {
  std::lock_guard<std::mutex> lock(_state->mutex);
  _state->gpio[pin] = level;
}

bool PhMockPeripheralProvider::pinLevel(int pin) const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  auto it = _state->gpio.find(pin);
  return it != _state->gpio.end() && it->second;
}

float PhMockPeripheralProvider::pwmDuty(int pin) const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  auto it = _state->pwm.find(pin);
  return it != _state->pwm.end() ? it->second : 0.0f;
}

std::unique_ptr<PhI2cBus>
PhMockPeripheralProvider::openI2c(const std::string &device,
                                  const PhI2cConfig &config) {
  (void)config;
  return device == kDeviceId ? std::make_unique<MockI2cBus>() : nullptr;
}

std::unique_ptr<PhSpiBus>
PhMockPeripheralProvider::openSpi(const std::string &device,
                                  const PhSpiConfig &config) {
  (void)config;
  return device == kDeviceId ? std::make_unique<MockSpiBus>() : nullptr;
}
