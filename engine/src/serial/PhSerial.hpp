#pragma once

// Shared serial port value types. Kept header-only so both the raw device
// (PhSerialPort) and the engine subsystem (PhSerialServer) share one
// vocabulary.

enum class PhSerialParity {
  None,
  Even,
  Odd,
};

enum class PhSerialStopBits {
  One,
  Two,
};

enum class PhSerialFlowControl {
  None,
  RtsCts,
  XonXoff,
};

struct PhSerialConfig {
  int baud = 115200;
  int dataBits = 8; // 5..8
  PhSerialParity parity = PhSerialParity::None;
  PhSerialStopBits stopBits = PhSerialStopBits::One;
  PhSerialFlowControl flowControl = PhSerialFlowControl::None;
  // Raise DTR, which a microcontroller with USB of its own waits for before it
  // says anything. Opening a port raises it by itself except on Windows.
  bool raiseDtr = false;

  bool operator==(const PhSerialConfig &) const = default;
};
