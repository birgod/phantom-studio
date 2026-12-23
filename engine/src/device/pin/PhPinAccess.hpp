#pragma once

#include "device/PhDeviceService.hpp"
#include "device/pin/PhPin.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// The service a pin header device offers: its pin map, and exclusive use of
// its lines and buses. Found on a device with findService<PhPinAccess>(),
// whatever plugin drives the header -- a board's own 40-pin header, a USB
// adapter, or anything else that can be asked for GPIO, PWM, a voltage, I2C or
// SPI.
//
// Everything is claimed before it is used and released after: a line held by
// one node is refused to the next, the way two programs cannot both drive one
// wire. Claims are by pin (GPIO, PWM, analog), by bus (I2C) and by bus + chip
// select (SPI), all within this one device -- pin 17 of another header is
// another line.
//
// What a claim asked for is kept with it, so a header whose settings change
// underneath (another cable chosen) reopens the claim with the same settings on
// its next use rather than leaving its holder with a dead handle.
//
// Safe from any thread; a call blocks for as long as the hardware takes.
class PH_API PhPinAccess : public PhDeviceService {
public:
  static constexpr const char *kKind = "pins";

  explicit PhPinAccess(std::string name)
      : PhDeviceService(kKind, std::move(name)) {}

  // The header's pins, for a picker. Empty when the header is not there.
  virtual std::vector<PhPinInfo> pins() const = 0;

  // ── GPIO (exclusive per pin) ───────────────────────────────────────────
  // False if the header cannot open the pin, or it is already claimed.
  virtual bool acquireGpio(int pin, const PhGpioConfig &config) = 0;
  virtual void releaseGpio(int pin) = 0;
  virtual bool isGpioAcquired(int pin) const = 0;
  // Drive / sample a claimed line. False if it is not claimed or fails.
  virtual bool writeGpio(int pin, bool level) = 0;
  virtual bool readGpio(int pin, bool &level) = 0;

  // ── PWM (exclusive per pin) ────────────────────────────────────────────
  virtual bool acquirePwm(int pin, const PhPwmConfig &config) = 0;
  virtual void releasePwm(int pin) = 0;
  virtual bool isPwmAcquired(int pin) const = 0;
  virtual bool setPwmDuty(int pin, float duty) = 0; // 0..1
  virtual bool setPwmFrequency(int pin, int frequencyHz) = 0;

  // ── Analog in (exclusive per pin) ──────────────────────────────────────
  virtual bool acquireAnalog(int pin) = 0;
  virtual void releaseAnalog(int pin) = 0;
  virtual bool isAnalogAcquired(int pin) const = 0;
  // 0..1 of what the pin measures at most. False while nothing was measured.
  virtual bool readAnalog(int pin, float &level) = 0;

  // ── I2C (exclusive per bus) ────────────────────────────────────────────
  virtual bool acquireI2c(const PhI2cConfig &config) = 0;
  virtual void releaseI2c(int bus) = 0;
  virtual bool isI2cAcquired(int bus) const = 0;
  // Write `tx` then read `readLength` bytes from `address` on `bus`.
  virtual bool i2cTransfer(int bus, int address, const std::string &tx,
                           std::string &rx, size_t readLength) = 0;

  // ── SPI (exclusive per bus + chip select) ──────────────────────────────
  virtual bool acquireSpi(const PhSpiConfig &config) = 0;
  virtual void releaseSpi(int bus, int cs) = 0;
  virtual bool isSpiAcquired(int bus, int cs) const = 0;
  // Full duplex on (bus, cs); `rx` comes back tx.size() long.
  virtual bool spiTransfer(int bus, int cs, const std::string &tx,
                           std::string &rx) = 0;
};

enum class PhPinUse {
  Any,
  Pwm,
  Analog,
};

// A pin map as a pin property's choices (PhMeta::OptionsMethod):
// "number\tlabel" per line, of the pins that can be put to `use`.
PH_API std::string phPinOptions(const std::vector<PhPinInfo> &pins,
                                PhPinUse use = PhPinUse::Any);
