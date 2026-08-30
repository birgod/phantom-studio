#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhPeripheral.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <vector>

class PhPeripheralProvider;

// Engine subsystem for the pin header (GPIO / PWM / I2C / SPI). Two roles,
// borrowed from existing subsystems:
//
//   * Provider registry (like PhRfidServer): platform backends are supplied by
//     plugins via registerProvider(), and every registered one stays live. A
//     built-in mock provider is registered at initialize() so graphs run on a
//     desktop with no hardware.
//   * Exclusive device ownership (like PhSerialServer): a GPIO line is opened
//     through the provider that owns its device and held here; a second acquire
//     of the same line is rejected until it is released.
//
// Everything is addressed by device id, not by pin number alone. A machine can
// have the board's own header and a USB GPIO adapter attached at once, and both
// call some line 17 -- so the device is what makes a pin mean something, and it
// is what the handles below are keyed by. Ids are "provider:local"
// ("mock:board"), the scheme PhRfidServer uses for readers.
class PH_API PhPeripheralServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPeripheralServer();
  ~PhPeripheralServer() override;

  PhPeripheralServer(const PhPeripheralServer &) = delete;
  PhPeripheralServer &operator=(const PhPeripheralServer &) = delete;
  PhPeripheralServer(PhPeripheralServer &&) = delete;
  PhPeripheralServer &operator=(PhPeripheralServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // ── Providers ──────────────────────────────────────────────────────────
  void registerProvider(const std::shared_ptr<PhPeripheralProvider> &provider);
  void unregisterProvider(const std::string &name);
  bool hasProvider(const std::string &name) const;
  std::vector<std::string> getProviderNames() const;

  // ── Devices ────────────────────────────────────────────────────────────
  // Every device every registered provider offers, ids qualified with the
  // provider name. Drives the editor's device dropdown.
  std::vector<PhPeripheralDeviceInfo> listDevices() const;
  // One device's identity and pin map (empty when no such device). Drives the
  // editor's pin dropdown, which is per device: two boards number their pins
  // independently, so one list of pins would be a list of two boards' pins.
  PhPeripheralDeviceInfo getDevice(const std::string &deviceId) const;

  // The device an id names, or empty when nothing answers to it.
  //
  // An empty id means "the only device there is": a graph that never had to
  // choose keeps running on a machine with one header (a desktop's mock
  // included), and the moment a second device is attached there is no obvious
  // one, so the caller is told to name it rather than being given a guess.
  // Callers resolve once and hold the answer -- the set can change underneath.
  std::string resolveDevice(const std::string &deviceId) const;

  // ── GPIO (exclusive per device+pin) ────────────────────────────────────
  // Open `pin` on `device`. Returns false if there is no such device, its
  // provider cannot open the pin, or the line is already acquired.
  bool acquireGpio(const std::string &device, int pin,
                   const PhGpioConfig &config);
  void releaseGpio(const std::string &device, int pin);
  bool isGpioAcquired(const std::string &device, int pin) const;

  // Drive / sample an acquired output/input line. False if it is not held.
  bool writeGpio(const std::string &device, int pin, bool level);
  bool readGpio(const std::string &device, int pin, bool &level);

  // ── PWM (exclusive per device+pin) ─────────────────────────────────────
  // Open a PWM channel on `pin` of `device`. Returns false if the device has no
  // PWM for that pin or the channel is already acquired.
  bool acquirePwm(const std::string &device, int pin,
                  const PhPwmConfig &config);
  void releasePwm(const std::string &device, int pin);
  bool isPwmAcquired(const std::string &device, int pin) const;

  // Update an acquired channel. `duty` is 0..1. False if it is not held.
  bool setPwmDuty(const std::string &device, int pin, float duty);
  bool setPwmFrequency(const std::string &device, int pin, int frequencyHz);

  // ── I2C (exclusive per device+bus) ─────────────────────────────────────
  bool acquireI2c(const std::string &device, const PhI2cConfig &config);
  void releaseI2c(const std::string &device, int bus);
  bool isI2cAcquired(const std::string &device, int bus) const;
  // Write `tx` then read `readLength` bytes from `address` on `bus`.
  bool i2cTransfer(const std::string &device, int bus, int address,
                   const std::string &tx, std::string &rx, size_t readLength);

  // ── SPI (exclusive per device+bus+chip-select) ─────────────────────────
  bool acquireSpi(const std::string &device, const PhSpiConfig &config);
  void releaseSpi(const std::string &device, int bus, int cs);
  bool isSpiAcquired(const std::string &device, int bus, int cs) const;
  // Full-duplex transfer on (bus, cs); `rx` sized to tx.size().
  bool spiTransfer(const std::string &device, int bus, int cs,
                   const std::string &tx, std::string &rx);
};
