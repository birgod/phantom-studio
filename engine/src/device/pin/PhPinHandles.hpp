#pragma once

#include "device/pin/PhPin.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Raw handles on one pin header, as the plugin that drives it opens them. A
// handle is exclusively owned by the header device that opened it
// (PhPinHeaderResource) and is blocking/synchronous by design -- the same
// contract as PhSerialPort. Consumers never hold one: they go through the
// device's PhPinAccess, which is what keeps two of them off the same line.

class PH_API PhGpioLine {
public:
  virtual ~PhGpioLine() = default;

  // Drive an output line (no-op / false on an input line).
  virtual bool write(bool level) = 0;
  // Sample a line's current level.
  virtual bool read(bool &level) = 0;
};

class PH_API PhPwmChannel {
public:
  virtual ~PhPwmChannel() = default;

  virtual bool setDuty(float duty) = 0; // 0..1
  virtual bool setFrequency(int frequencyHz) = 0;
  virtual bool enable(bool on) = 0;
};

class PH_API PhAnalogInput {
public:
  virtual ~PhAnalogInput() = default;

  // The voltage on the pin over what it measures at most, 0..1. False while
  // there is no measurement yet.
  virtual bool read(float &level) = 0;
};

class PH_API PhI2cBus {
public:
  virtual ~PhI2cBus() = default;

  // Combined transfer against `address`: write `tx` (if non-empty), then read
  // `readLength` bytes into `rx` (if non-zero). `rx` is resized to the number
  // of bytes actually read. Returns false on bus error / NAK.
  virtual bool transfer(int address, const std::string &tx, std::string &rx,
                        size_t readLength) = 0;
};

class PH_API PhSpiBus {
public:
  virtual ~PhSpiBus() = default;

  // Full-duplex transfer; `rx` is resized to tx.size() (each MOSI byte clocks
  // one MISO byte back).
  virtual bool transfer(const std::string &tx, std::string &rx) = 0;
};
