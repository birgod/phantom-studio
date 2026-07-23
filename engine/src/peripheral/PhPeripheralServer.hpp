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
//   * Provider registry (like PhPhysicsServer): platform backends are supplied
//     by plugins via registerProvider(); one is active at a time. A built-in
//     mock provider is registered and made active at initialize() so graphs run
//     on a desktop with no hardware.
//   * Exclusive device ownership (like PhSerialServer): a GPIO line is opened
//     through the active provider and owned here; a second acquire of the same
//     pin is rejected until it is released.
//
// Provider-agnostic by design: nodes address pins by logical number, so the
// same graph runs on any registered board — only the active provider changes.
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

  // The active backend. Setting an unknown name is a no-op. Registering the
  // first non-mock provider makes it active automatically.
  void setActiveProvider(const std::string &name);
  std::string getActiveProviderName() const;

  // Pin map of the active provider (empty if none). Drives the editor dropdown.
  PhBoardInfo board() const;

  // ── GPIO (exclusive per pin) ───────────────────────────────────────────
  // Open `pin` on the active provider. Returns false if there is no active
  // provider, the provider cannot open it, or the pin is already acquired.
  bool acquireGpio(int pin, const PhGpioConfig &config);
  void releaseGpio(int pin);
  bool isGpioAcquired(int pin) const;

  // Drive / sample an acquired output/input line. False if `pin` is not held.
  bool writeGpio(int pin, bool level);
  bool readGpio(int pin, bool &level);

  // ── PWM (exclusive per pin) ────────────────────────────────────────────
  // Open a PWM channel on `pin` via the active provider. Returns false if the
  // provider has no PWM for that pin or the channel is already acquired.
  bool acquirePwm(int pin, const PhPwmConfig &config);
  void releasePwm(int pin);
  bool isPwmAcquired(int pin) const;

  // Update an acquired channel. `duty` is 0..1. False if `pin` is not held.
  bool setPwmDuty(int pin, float duty);
  bool setPwmFrequency(int pin, int frequencyHz);

  // ── I2C (exclusive per bus) ────────────────────────────────────────────
  bool acquireI2c(const PhI2cConfig &config);
  void releaseI2c(int bus);
  bool isI2cAcquired(int bus) const;
  // Write `tx` then read `readLength` bytes from `address` on `bus`.
  bool i2cTransfer(int bus, int address, const std::string &tx,
                   std::string &rx, size_t readLength);

  // ── SPI (exclusive per bus+chip-select) ────────────────────────────────
  bool acquireSpi(const PhSpiConfig &config);
  void releaseSpi(int bus, int cs);
  bool isSpiAcquired(int bus, int cs) const;
  // Full-duplex transfer on (bus, cs); `rx` sized to tx.size().
  bool spiTransfer(int bus, int cs, const std::string &tx, std::string &rx);
};
