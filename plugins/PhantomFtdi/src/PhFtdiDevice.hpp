#pragma once

#include "PhFtdiIo.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <optional>

// One opened FTDI channel, and everything that channel can be asked to do.
//
// The chip has one direction register and one value register per byte -- not
// one per pin -- so GPIO, SPI and I2C are not independent devices sharing a
// bus, they are three uses of the same two registers. That is why they live in
// one object: the shadow of those registers has to be single, and a pin that
// SPI is clocking cannot also be a GPIO line. PhPeripheralServer enforces
// exclusivity per pin and per bus separately and cannot see that overlap, so
// the reservation below is where it is actually caught.
//
// MPSSE parts do all three through the command engine. The rest get bit-bang
// GPIO only: with no command engine there is nothing to clock a bus with.

// AD3..AD7 can serve as chip selects, AD3 by convention. Beyond that the pins
// are wanted for something else.
inline constexpr int kPhFtdiSpiChipSelects = 5;
constexpr int phFtdiSpiCsBit(int cs) { return 3 + cs; }

// SCK, MOSI (DO) and MISO (DI) are wired into the MPSSE engine and are not
// negotiable.
inline constexpr int kPhFtdiSckBit = 0;
inline constexpr int kPhFtdiMosiBit = 1;
inline constexpr int kPhFtdiMisoBit = 2;

// I2C reuses the same three: SCL on AD0, SDA on AD1 driving and AD2 sensing,
// the two tied together on the board.
inline constexpr int kPhFtdiSclBit = 0;
inline constexpr int kPhFtdiSdaOutBit = 1;
inline constexpr int kPhFtdiSdaInBit = 2;

class PhFtdiDevice {
public:
  PhFtdiDevice(std::unique_ptr<PhFtdiIo> io, PhFtdiChip chip, int channel);
  ~PhFtdiDevice();

  PhFtdiDevice(const PhFtdiDevice &) = delete;
  PhFtdiDevice &operator=(const PhFtdiDevice &) = delete;

  // Enter the mode this channel will run in and settle its pins. False leaves
  // the channel unusable rather than half-configured.
  bool open();

  bool usesMpsse() const { return _mpsse; }

  // ── GPIO ───────────────────────────────────────────────────────────────
  // `bit` is a bit of this channel, 0..15 (see PhFtdi.hpp). Refused when the
  // part does not bring the pin out, when it is already a GPIO line, or when a
  // bus is clocking it.
  bool claimGpio(int bit, const PhGpioConfig &config);
  void releaseGpio(int bit);
  bool writeGpio(int bit, bool level);
  bool readGpio(int bit, bool &level);

  // ── SPI ────────────────────────────────────────────────────────────────
  // `config.cs` picks the chip select pin (0 -> AD3). Modes 0 and 2 only: the
  // MPSSE clocks a whole byte per command, which the CPHA=1 modes' half-bit
  // lead-in cannot be expressed as.
  bool claimSpi(const PhSpiConfig &config);
  void releaseSpi(int cs);
  // Full duplex: `rx` is sized to tx.size().
  bool spiTransfer(int cs, const std::string &tx, std::string &rx);

  // ── I2C ────────────────────────────────────────────────────────────────
  bool claimI2c(const PhI2cConfig &config);
  void releaseI2c();
  // Write `tx`, then read `readLength` bytes, with a repeated start between
  // them when both are asked for.
  bool i2cTransfer(int address, const std::string &tx, std::string &rx,
                   size_t readLength);

private:
  bool configureMpsseLocked();
  bool syncMpsseLocked();
  bool setClockLocked(int hz, bool threePhase);
  bool pushPortLocked();
  std::string portCommandLocked() const;
  bool applySpiSettingsLocked(int cs);
  void releaseSpiLocked(int cs);

  // Each appends to `commands` and moves the shadow with it, so the two never
  // drift apart. `holds` repeats the state to give the line the setup time the
  // bus asks for -- one command is one MPSSE clock's worth.
  void i2cLinesLocked(std::string &commands, bool scl, bool sda, int holds = 1);
  void i2cStartLocked(std::string &commands);
  void i2cRepeatedStartLocked(std::string &commands);
  void i2cStopLocked(std::string &commands);

  std::unique_ptr<PhFtdiIo> _io;
  PhFtdiChipInfo _info;
  int _channel = 0;
  bool _mpsse = false;
  bool _opened = false;

  mutable std::mutex _mutex;

  // The shadow of the chip's two direction/value register pairs, index 0 = low
  // byte. Every claim and every write goes through this, because the registers
  // are byte-wide and a read-modify-write against the real chip would cost a
  // USB round trip per pin.
  unsigned char _direction[2] = {0, 0};
  unsigned char _value[2] = {0, 0};

  std::uint16_t _claimedGpio = 0; // bits held as GPIO lines
  std::uint16_t _reserved = 0;    // bits a bus is clocking

  std::map<int, PhSpiConfig> _spi; // cs -> how that select was claimed
  int _activeSpi = -1;             // cs whose clock/mode the chip is set to
  std::optional<PhI2cConfig> _i2c;
};
