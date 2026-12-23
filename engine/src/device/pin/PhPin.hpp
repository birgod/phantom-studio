#pragma once

#include <string>
#include <vector>

// Pin header value types. Header-only so the raw handles (in the plugins that
// drive a header), the header device (PhPinHeaderResource), its service
// (PhPinAccess) and the graph nodes all share one vocabulary -- the same split
// PhSerial.hpp uses for UART. Covers what a Raspberry Pi / Jetson 40-pin
// header, a USB adapter or a microcontroller offers: GPIO, PWM, analog in, I2C,
// SPI. (UART stays with PhSerial.)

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

// One entry in a header's pin map. `number` is the logical line the plugin
// addresses (BCM number on Raspberry Pi); `physical` is the 1-based header pin
// position (or -1 if unknown). `label` is the human name shown in the editor.
//
// A pin number only means something on the header it is counted on: two
// adapters that both have a line 17 are two lines, which is why a pin is
// always named together with its device.
struct PhPinInfo {
  int number = -1;
  int physical = -1;
  std::string label;
  bool supportsPwm = false;
  bool supportsAnalog = false; // measures a voltage

  bool operator==(const PhPinInfo &) const = default;
};
