#pragma once

#include "PhFtdi.hpp"

#include <memory>
#include <string>
#include <vector>

// The bytes in and out of one FTDI channel, and nothing else.
//
// Everything the plugin does to a chip is a byte sequence -- MPSSE is a command
// language, bit-bang is a register write -- so putting the library behind this
// one interface is what lets PhFtdiDevice be tested against a scripted chip.
// The bugs that actually happen here are in the sequences (which byte, which
// order, which direction register), and those are exactly what a fake answers.

enum class PhFtdiBitMode {
  Reset,   // back to UART/FIFO
  Bitbang, // asynchronous bit-bang, low byte only
  Mpsse,   // command engine
};

class PhFtdiIo {
public:
  virtual ~PhFtdiIo() = default;

  // `directions` is a bit per low-byte pin, 1 = output. Ignored in Mpsse mode,
  // where directions travel as commands instead.
  virtual bool setBitMode(unsigned char directions, PhFtdiBitMode mode) = 0;

  virtual bool write(const std::string &bytes) = 0;
  // Exactly `length` bytes appended to `into`, or false. FTDI reads come back
  // short, so an implementation loops against a deadline rather than failing on
  // the first partial answer.
  virtual bool read(std::string &into, size_t length) = 0;

  // Sample the pins directly. The bit-bang path's only way to read, since
  // there is no command engine to ask.
  virtual bool readPins(unsigned char &pins) = 0;

  virtual bool flush() = 0;
  virtual std::string lastError() const = 0;
};

// ── libftdi ──────────────────────────────────────────────────────────────

// Opens channel `channel` (0 = A) of the device at `busNumber`/`address`.
// Addressed by USB topology rather than by serial because two devices with the
// same EEPROM are common and only the topology tells them apart.
std::unique_ptr<PhFtdiIo> phFtdiOpenIo(const PhFtdiDeviceInfo &device,
                                       int channel);

// Every attached FTDI device, including the ids named in `extraIds` (parts
// re-branded with a custom EEPROM, which no standard scan can find).
std::vector<PhFtdiDeviceInfo>
phFtdiEnumerate(const std::vector<std::string> &extraIds);
