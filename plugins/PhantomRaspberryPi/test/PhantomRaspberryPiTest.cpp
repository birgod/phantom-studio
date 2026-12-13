#include <device/pin/PhPinAccess.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/device/PhGpioWriteNode.hpp>
#include "PhRaspberryPiHeaderResource.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

namespace {
const PhPinInfo *findPin(const std::vector<PhPinInfo> &pins, int bcm) {
  auto it = std::find_if(pins.begin(), pins.end(),
                         [bcm](const PhPinInfo &p) { return p.number == bcm; });
  return it != pins.end() ? &*it : nullptr;
}
} // namespace

// ── Hardware-free: the pin map is well-formed regardless of the host ────────

TEST(PhRaspberryPiHeaderResource, IsANewPinHeaderAsset) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("RaspberryPiHeaderResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstructorCount(), 1u);
}

TEST(PhRaspberryPiHeaderResource, ExposesHeaderPins) {
  PhRaspberryPiHeaderResource header;
  auto access = header.findService<PhPinAccess>();
  ASSERT_TRUE(access);
  const std::vector<PhPinInfo> pins = access->pins();
  EXPECT_FALSE(pins.empty());

  const PhPinInfo *gpio17 = findPin(pins, 17);
  ASSERT_NE(gpio17, nullptr);
  EXPECT_EQ(gpio17->label, "GPIO17");
  EXPECT_EQ(gpio17->physical, 11); // BCM17 sits on physical pin 11
  EXPECT_FALSE(gpio17->supportsPwm);

  const PhPinInfo *gpio18 = findPin(pins, 18);
  ASSERT_NE(gpio18, nullptr);
  EXPECT_TRUE(gpio18->supportsPwm); // BCM18 is a hardware-PWM line
}

// ── Real hardware: opt-in, so CI and dev desktops skip it. Non-destructive:
// opens a line as an INPUT (pull-up) and reads it, exercising the full
// c-periphery character-device path without driving any pin.
//   PH_RPI_HW_TEST=1   enable
//   PH_RPI_HW_PIN=<n>  BCM line to probe (default 17)
//   PH_GPIOCHIP=<path> override the gpiochip (default /dev/gpiochip0)
TEST(PhRaspberryPiHeaderResource, ReadsInputPinOnHardware) {
  if (!std::getenv("PH_RPI_HW_TEST"))
    GTEST_SKIP() << "set PH_RPI_HW_TEST=1 to run on a real board";

  const char *pinEnv = std::getenv("PH_RPI_HW_PIN");
  const int pin = pinEnv ? std::atoi(pinEnv) : 17;

  PhRaspberryPiHeaderResource header;
  auto access = header.findService<PhPinAccess>();
  PhGpioConfig config;
  config.direction = PhPinDirection::Input;
  config.pull = PhPinPull::Up;
  ASSERT_TRUE(access->acquireGpio(pin, config))
      << "openGpio failed (check gpiochip path/permissions)";

  bool level = false;
  EXPECT_TRUE(access->readGpio(pin, level)); // value depends on wiring
}

// Real hardware, opt-in and DESTRUCTIVE (it drives a pin), so doubly gated: it
// only runs when you point it at a pin wired to an LED. This is the full stack
// the LED goal targets -- PhGpioWriteNode -> the header device -> the
// character device -- and it blinks the LED a few times.
//   PH_RPI_HW_OUT_TEST=1  enable
//   PH_RPI_HW_PIN=<n>     BCM line wired to the LED (default 17)
TEST(PhRaspberryPiHeaderResource, BlinksLedThroughNodeStack) {
  if (!std::getenv("PH_RPI_HW_OUT_TEST"))
    GTEST_SKIP() << "set PH_RPI_HW_OUT_TEST=1 (LED wired) to run";

  const char *pinEnv = std::getenv("PH_RPI_HW_PIN");
  const int pin = pinEnv ? std::atoi(pinEnv) : 17;

  auto header = std::make_shared<PhRaspberryPiHeaderResource>();
  PhGpioWriteNode node;
  node.setDevice(std::static_pointer_cast<PhSensorSourceResource>(header));
  node.setPin(pin);
  node.sceneLoad();
  node.sceneStart();
  ASSERT_TRUE(header->findService<PhPinAccess>()->isGpioAcquired(pin))
      << "could not acquire pin " << pin;

  for (int i = 0; i < 6; ++i) {
    node.getInputs()[0]->setValue(PhVariant(i % 2 == 0));
    node.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  // Leave the LED off.
  node.getInputs()[0]->setValue(PhVariant(false));
  node.process();

  node.sceneStop();
  node.sceneUnload();
}
