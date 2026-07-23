#include "PhMockPeripheralProvider.hpp"

namespace {

// A Raspberry-Pi-like 40-pin header: BCM 0..27 exposed as GPIO, with the four
// hardware-PWM-capable lines flagged. Enough for the editor pin dropdown and
// for validating pins without a real board attached.
PhBoardInfo makeMockBoard() {
  PhBoardInfo info;
  info.model = "Mock Board";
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
  explicit MockGpioLine(bool initialLevel) : _level(initialLevel) {}

  bool write(bool level) override {
    _level = level;
    return true;
  }
  bool read(bool &level) override {
    level = _level;
    return true;
  }

private:
  bool _level = false;
};

class MockPwmChannel : public PhPwmChannel {
public:
  explicit MockPwmChannel(const PhPwmConfig &config)
      : _duty(config.duty), _frequencyHz(config.frequencyHz) {}

  bool setDuty(float duty) override {
    _duty = duty;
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
  float _duty = 0.0f;
  int _frequencyHz = 1000;
  bool _enabled = false;
};

} // namespace

std::string PhMockPeripheralProvider::name() const { return kName; }

PhBoardInfo PhMockPeripheralProvider::board() const { return makeMockBoard(); }

std::unique_ptr<PhGpioLine>
PhMockPeripheralProvider::openGpio(int pin, const PhGpioConfig &config) {
  (void)pin;
  return std::make_unique<MockGpioLine>(config.initialLevel);
}

std::unique_ptr<PhPwmChannel>
PhMockPeripheralProvider::openPwm(int pin, const PhPwmConfig &config) {
  (void)pin;
  return std::make_unique<MockPwmChannel>(config);
}
