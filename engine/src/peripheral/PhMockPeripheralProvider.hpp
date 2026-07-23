#pragma once

#include "PhApi.hpp"
#include "PhPeripheralProvider.hpp"
#include <memory>

// Built-in provider that simulates a pin header in memory. Registered by
// PhPeripheralServer at initialize() so graphs that drive GPIO/PWM run on a
// desktop with no hardware (and so the LED goal is testable without a board).
//
// Pin state is shared across all handles this provider hands out: writing an
// output line is visible to a subsequent read (loopback), and setPinLevel()
// injects an input transition so PhGpioReadNode / edge detection can be tested.
class PH_API PhMockPeripheralProvider : public PhPeripheralProvider {
public:
  static constexpr const char *kName = "mock";

  PhMockPeripheralProvider();
  ~PhMockPeripheralProvider() override;

  std::string name() const override;
  PhBoardInfo board() const override;
  std::unique_ptr<PhGpioLine> openGpio(int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(int pin,
                                        const PhPwmConfig &config) override;
  std::unique_ptr<PhI2cBus> openI2c(const PhI2cConfig &config) override;
  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config) override;

  // Test/simulation hooks (electrical levels, before any active-low inversion).
  void setPinLevel(int pin, bool level); // simulate an input transition
  bool pinLevel(int pin) const;
  float pwmDuty(int pin) const;

  // Shared pin state, referenced by the handles this provider hands out. Public
  // so those handles can hold it; opaque (defined in the .cpp) to callers.
  struct State;

private:
  std::shared_ptr<State> _state;
};
