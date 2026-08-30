#pragma once

#include "PhApi.hpp"
#include "PhPeripheral.hpp"
#include <memory>
#include <string>
#include <vector>

// Raw device handles. A handle is exclusively owned by whoever opened it
// (PhPeripheralServer), blocking/synchronous by design — the same contract as
// PhSerialPort. Concrete handles live in the backend (a plugin wrapping
// c-periphery for Raspberry Pi / Jetson, or the built-in mock).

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

// A backend for one kind of pin header. Plugins implement this and register an
// instance with PhPeripheralServer.
//
// Providers are not mutually exclusive: a machine can have the board's own
// header and a USB GPIO adapter plugged in at the same time, and both belong in
// the dropdown -- so every registered provider stays live and devices are
// addressed by id, the way PhRfidProvider's readers are. Which pin header a
// node drives is the node's to say; nothing here is "the" board.
//
// The open* factories return nullptr for anything a device does not support, so
// a backend can implement capabilities incrementally -- only openGpio and the
// identity methods are required.
class PH_API PhPeripheralProvider {
public:
  virtual ~PhPeripheralProvider() = default;

  virtual std::string name() const = 0; // "mock" / "raspberrypi" / "jetson"

  // Devices this backend can currently open, with provider-local ids and their
  // pin maps. A soldered header is always there; an adapter comes and goes with
  // the cable, so this is a snapshot either way.
  virtual std::vector<PhPeripheralDeviceInfo> listDevices() const = 0;

  virtual std::unique_ptr<PhGpioLine>
  openGpio(const std::string &device, int pin, const PhGpioConfig &config) = 0;

  virtual std::unique_ptr<PhPwmChannel>
  openPwm(const std::string &device, int pin, const PhPwmConfig &config) {
    (void)device;
    (void)pin;
    (void)config;
    return nullptr;
  }
  virtual std::unique_ptr<PhI2cBus> openI2c(const std::string &device,
                                            const PhI2cConfig &config) {
    (void)device;
    (void)config;
    return nullptr;
  }
  virtual std::unique_ptr<PhSpiBus> openSpi(const std::string &device,
                                            const PhSpiConfig &config) {
    (void)device;
    (void)config;
    return nullptr;
  }
};
