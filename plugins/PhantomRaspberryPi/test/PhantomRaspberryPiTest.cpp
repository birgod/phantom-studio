#include "PhRaspberryPiProvider.hpp"
#include <PhGpioWriteNode.hpp>
#include <PhGraphPort.hpp>
#include <PhPeripheral.hpp>
#include <PhPeripheralServer.hpp>
#include <PhVariant.hpp>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <gtest/gtest.h>
#include <memory>
#include <thread>

namespace {
const PhPinInfo *findPin(const PhBoardInfo &board, int bcm) {
  auto it = std::find_if(board.pins.begin(), board.pins.end(),
                         [bcm](const PhPinInfo &p) { return p.number == bcm; });
  return it != board.pins.end() ? &*it : nullptr;
}
} // namespace

// ── Hardware-free: board map is well-formed regardless of the host ──────────

TEST(PhRaspberryPiProvider, NameIsStable) {
  PhRaspberryPiProvider provider;
  EXPECT_EQ(provider.name(), "raspberrypi");
}

TEST(PhRaspberryPiProvider, BoardExposesHeaderPins) {
  PhRaspberryPiProvider provider;
  PhBoardInfo board = provider.board();

  EXPECT_NE(board.model.find("Raspberry Pi"), std::string::npos);
  EXPECT_FALSE(board.pins.empty());

  const PhPinInfo *gpio17 = findPin(board, 17);
  ASSERT_NE(gpio17, nullptr);
  EXPECT_EQ(gpio17->label, "GPIO17");
  EXPECT_EQ(gpio17->physical, 11); // BCM17 sits on physical pin 11
  EXPECT_FALSE(gpio17->supportsPwm);

  const PhPinInfo *gpio18 = findPin(board, 18);
  ASSERT_NE(gpio18, nullptr);
  EXPECT_TRUE(gpio18->supportsPwm); // BCM18 is a hardware-PWM line
}

// ── Real hardware: opt-in, so CI and dev desktops skip it. Non-destructive:
// opens a line as an INPUT (pull-up) and reads it, exercising the full
// c-periphery character-device path without driving any pin.
//   PH_RPI_HW_TEST=1   enable
//   PH_RPI_HW_PIN=<n>  BCM line to probe (default 17)
//   PH_GPIOCHIP=<path> override the gpiochip (default /dev/gpiochip0)
TEST(PhRaspberryPiProvider, ReadsInputPinOnHardware) {
  if (!std::getenv("PH_RPI_HW_TEST"))
    GTEST_SKIP() << "set PH_RPI_HW_TEST=1 to run on a real board";

  const char *pinEnv = std::getenv("PH_RPI_HW_PIN");
  const int pin = pinEnv ? std::atoi(pinEnv) : 17;

  PhRaspberryPiProvider provider;
  PhGpioConfig config;
  config.direction = PhPinDirection::Input;
  config.pull = PhPinPull::Up;

  auto line = provider.openGpio(pin, config);
  ASSERT_NE(line, nullptr) << "openGpio failed (check gpiochip path/permissions)";

  bool level = false;
  EXPECT_TRUE(line->read(level)); // value depends on wiring; the call must work
}

// Real hardware, opt-in and DESTRUCTIVE (it drives a pin), so doubly gated: it
// only runs when you point it at a pin wired to an LED. This is the full stack
// the LED goal targets — PhGpioWriteNode -> PhPeripheralServer -> the real
// provider -> the character device — and it blinks the LED a few times.
//   PH_RPI_HW_OUT_TEST=1  enable
//   PH_RPI_HW_PIN=<n>     BCM line wired to the LED (default 17)
TEST(PhRaspberryPiProvider, BlinksLedThroughNodeStack) {
  if (!std::getenv("PH_RPI_HW_OUT_TEST"))
    GTEST_SKIP() << "set PH_RPI_HW_OUT_TEST=1 (LED wired) to run";

  const char *pinEnv = std::getenv("PH_RPI_HW_PIN");
  const int pin = pinEnv ? std::atoi(pinEnv) : 17;

  PhPeripheralServer server;
  ASSERT_TRUE(server.initialize());
  // Registering the real provider makes it active in place of the mock.
  server.registerProvider(std::make_shared<PhRaspberryPiProvider>());
  ASSERT_EQ(server.getActiveProviderName(), "raspberrypi");

  PhGpioWriteNode node;
  node.setPeripheralServer(&server);
  node.setPin(pin);
  node.start();
  ASSERT_TRUE(server.isGpioAcquired(pin)) << "could not acquire pin " << pin;

  for (int i = 0; i < 6; ++i) {
    node.getInputs()[0]->setValue(PhVariant(i % 2 == 0));
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  // Leave the LED off.
  node.getInputs()[0]->setValue(PhVariant(false));
  node.process();

  node.stop();
  server.finalize();
}
