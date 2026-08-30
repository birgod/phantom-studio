#pragma once

#include <PhPeripheral.hpp>
#include <cstdint>
#include <string>
#include <vector>

// The vocabulary of an FTDI part, kept free of libftdi so that everything
// above it -- the pin map, the MPSSE engine, the provider -- can be exercised
// against a scripted byte stream. Only PhFtdiIo speaks to the library.

// What the plugin needs to know about a part. Anything finer (revision, EEPROM
// contents) does not change how it is driven.
enum class PhFtdiChip {
  Unknown,
  FT232R,  // one channel, bit-bang only
  FT230X,  // FT-X family; one channel, bit-bang only
  FT2232D, // two channels, MPSSE on A/B, 12 MHz base
  FT2232H, // two channels, MPSSE on A/B, 60 MHz base
  FT4232H, // four channels, MPSSE on A/B only
  FT232H,  // one channel, MPSSE, 60 MHz base
};

// The capabilities that decide what a provider may offer for a part.
struct PhFtdiChipInfo {
  const char *name = "Unknown";
  int channels = 1;
  // Channels with an MPSSE engine, counted from A. On an FT4232H only the
  // first two have one -- C and D are UART/bit-bang only.
  int mpsseChannels = 0;
  // Pins per channel. 16 where the part brings out both bytes (ADBUS+ACBUS),
  // 8 where it brings out one -- an FT4232H spends its pin budget on channels
  // instead, so it has no high byte at all.
  int bitsPerChannel = 8;
  // 60 MHz master clock with a divide-by-5 prescaler that has to be switched
  // off, and open-drain ("drive only zero") control needed for I2C.
  bool highSpeed = false;
};

PhFtdiChipInfo phFtdiChipInfo(PhFtdiChip chip);

// The part behind a USB id, which is how a device is identified before it is
// opened. 0x6010 covers both the FT2232D and the FT2232H, told apart by
// bcdDevice exactly as libftdi tells them apart -- 0x0500 is the D, 0x0700 the
// H.
PhFtdiChip phFtdiChipFor(int productId, int bcdDevice);

// ── Pins ─────────────────────────────────────────────────────────────────
//
// A logical pin is `channel * 16 + bit`, and a bit is FTDI's own numbering:
// 0..7 are the low byte (ADBUS / AD0..AD7), 8..15 the high byte (ACBUS /
// AC0..AC7). So AD0 of channel A is 0 and BC3 is 27, and the labels the editor
// shows are the names printed on every breakout board.
//
// The two bytes are not decoration: the chip has one direction register and
// one value register per byte, so which byte a pin is in decides which MPSSE
// command carries it.
inline constexpr int kPhFtdiBitsPerChannel = 16;

constexpr int phFtdiPin(int channel, int bit) {
  return channel * kPhFtdiBitsPerChannel + bit;
}
constexpr int phFtdiChannelOf(int pin) { return pin / kPhFtdiBitsPerChannel; }
constexpr int phFtdiBitOf(int pin) { return pin % kPhFtdiBitsPerChannel; }

// "AD0", "AC7", "BD3" ... Empty for a pin outside the encoding.
std::string phFtdiPinLabel(int pin);

// The pin map published to the editor. An MPSSE channel contributes whatever
// bytes the part brings out; a bit-bang-only channel contributes the low byte
// alone, because that is all asynchronous bit-bang can reach.
std::vector<PhPinInfo> phFtdiPinMap(PhFtdiChip chip);

// ── Devices ──────────────────────────────────────────────────────────────

// One attached FTDI device, as enumeration finds it.
struct PhFtdiDeviceInfo {
  int vendorId = 0;
  int productId = 0;
  std::string serial; // EEPROM serial; empty on parts programmed without one
  std::string description; // EEPROM product string
  PhFtdiChip chip = PhFtdiChip::Unknown;
  std::uint8_t busNumber = 0; // USB topology, used to open the exact device
  std::uint8_t address = 0;

  // How a device is named in settings and in the log. The serial when there is
  // one -- it survives being unplugged and moved to another port, which the
  // bus address does not.
  std::string id() const;
};

// One attached part as a pin header: the id a scene stores, the name a person
// reads off the cable, and the pins its silicon brings out. Every attached part
// is a device of its own -- three identical cables are three headers, and a pin
// number means nothing until one of them is named.
PhPeripheralDeviceInfo phFtdiDeviceInfo(const PhFtdiDeviceInfo &device);

// Does `pattern` name this device? Matches the serial, the description or the
// "0403:6014" form, so a user can write whichever of the three they can read
// off the part.
bool phFtdiMatches(const PhFtdiDeviceInfo &device, const std::string &pattern);

// "0403:6014" -> {0x0403, 0x6014}. False for anything else.
bool phFtdiParseUsbId(const std::string &text, int &vendorId, int &productId);
