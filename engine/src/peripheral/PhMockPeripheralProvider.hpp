#pragma once

#include "PhApi.hpp"
#include "PhPeripheralProvider.hpp"

// Built-in provider that simulates a pin header in memory. Registered by
// PhPeripheralServer at initialize() so graphs that drive GPIO/PWM run on a
// desktop with no hardware (and so the LED goal is testable without a board).
// GPIO lines are loopback: read() returns whatever was last written.
class PH_API PhMockPeripheralProvider : public PhPeripheralProvider {
public:
  static constexpr const char *kName = "mock";

  std::string name() const override;
  PhBoardInfo board() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override;
};
