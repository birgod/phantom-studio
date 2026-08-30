#pragma once

#include "PhApi.hpp"
#include "PhPeripheralProvider.hpp"
#include <memory>
#include <string>
#include <vector>

// Built-in provider that simulates a pin header in memory. Registered by
// PhPeripheralServer at initialize() so graphs that drive GPIO/PWM run on a
// desktop with no hardware (and so the LED goal is testable without a board).
//
// One instance publishes one device ("board"), because the empty device id a
// node starts with means "the only device there is" -- a desktop that grew a
// second simulated header would stop resolving it. A test that needs two
// devices registers a second instance under another `name`, which is the case a
// pin number alone cannot tell apart.
//
// Pin state is per instance and shared across all handles it hands out: writing
// an output line is visible to a subsequent read (loopback), and setPinLevel()
// injects an input transition so PhGpioReadNode / edge detection can be tested.
class PH_API PhMockPeripheralProvider : public PhPeripheralProvider {
public:
  static constexpr const char *kName = "mock";
  static constexpr const char *kDeviceId = "board";

  explicit PhMockPeripheralProvider(std::string name = kName);
  ~PhMockPeripheralProvider() override;

  std::string name() const override;
  std::vector<PhPeripheralDeviceInfo> listDevices() const override;
  std::unique_ptr<PhGpioLine> openGpio(const std::string &device, int pin,
                                       const PhGpioConfig &config) override;
  std::unique_ptr<PhPwmChannel> openPwm(const std::string &device, int pin,
                                        const PhPwmConfig &config) override;
  std::unique_ptr<PhI2cBus> openI2c(const std::string &device,
                                    const PhI2cConfig &config) override;
  std::unique_ptr<PhSpiBus> openSpi(const std::string &device,
                                    const PhSpiConfig &config) override;

  // Test/simulation hooks (electrical levels, before any active-low inversion).
  void setPinLevel(int pin, bool level); // simulate an input transition
  bool pinLevel(int pin) const;
  float pwmDuty(int pin) const;

  // Shared pin state, referenced by the handles this provider hands out. Public
  // so those handles can hold it; opaque (defined in the .cpp) to callers.
  struct State;

private:
  std::string _name;
  std::shared_ptr<State> _state;
};
