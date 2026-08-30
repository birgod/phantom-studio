#pragma once

#include <string>
#include <vector>

// Shared peripheral (pin header) value types. Header-only so the raw device
// handles (in provider plugins), the mock provider, the engine subsystem
// (PhPeripheralServer) and the graph nodes all share one vocabulary — the same
// split PhSerial.hpp uses for UART. Covers the Raspberry Pi / Jetson 40-pin
// header: GPIO, PWM, I2C, SPI. (UART stays with PhSerial.)

enum class PhPinDirection {
  Input,
  Output,
};

// Input bias.
enum class PhPinPull {
  None,
  Up,
  Down,
};

// Output driver.
enum class PhPinDrive {
  PushPull,
  OpenDrain,
  OpenSource,
};

// Edge to trigger an input event/interrupt on.
enum class PhPinEdge {
  None,
  Rising,
  Falling,
  Both,
};

// How a GPIO line is opened. `initialLevel` only applies to outputs.
struct PhGpioConfig {
  PhPinDirection direction = PhPinDirection::Output;
  PhPinPull pull = PhPinPull::None;
  PhPinDrive drive = PhPinDrive::PushPull;
  bool initialLevel = false;

  bool operator==(const PhGpioConfig &) const = default;
};

struct PhPwmConfig {
  int frequencyHz = 1000;
  float duty = 0.0f; // 0..1

  bool operator==(const PhPwmConfig &) const = default;
};

struct PhI2cConfig {
  int bus = 1;
  int address = 0x00;
  int speedHz = 100000;

  bool operator==(const PhI2cConfig &) const = default;
};

struct PhSpiConfig {
  int bus = 0;
  int cs = 0;
  int mode = 0; // SPI mode 0..3
  int speedHz = 1000000;

  bool operator==(const PhSpiConfig &) const = default;
};

// One entry in a board's pin map. `number` is the logical line the provider
// addresses (BCM number on Raspberry Pi); `physical` is the 1-based header pin
// position (or -1 if unknown). `label` is the human name shown in the editor.
struct PhPinInfo {
  int number = -1;
  int physical = -1;
  std::string label;
  bool supportsPwm = false;
};

// One addressable pin header: the board's own 40-pin header, a USB GPIO
// adapter, an I/O expander on a bus. A pin number only means something
// alongside the device it is counted on, so this is what a node names and what
// the server keys its open handles by -- two adapters that both call a line 17
// stay two lines.
//
// `id` is provider-local as a provider publishes it ("board", "ftdi0") and
// "provider:local" once PhPeripheralServer has qualified it, the same scheme
// PhRfidReaderInfo uses. `name` is the human name shown in the editor.
struct PhPeripheralDeviceInfo {
  std::string id;
  std::string name;
  std::string provider; // filled in by PhPeripheralServer
  std::vector<PhPinInfo> pins;

  bool operator==(const PhPeripheralDeviceInfo &) const = default;
};
