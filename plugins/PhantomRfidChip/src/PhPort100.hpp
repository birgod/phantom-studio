#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Sony NFC Port-100 (RC-S380). Not a PC/SC reader: it is an NFC frontend chip
// in a USB shell, so the frame protocol and the ISO14443A activation sequence
// are driven from here. That is the same relationship PhantomRfidChip has with
// an MFRC522 on SPI -- only the transport differs.
//
// Two layers, because they fail differently: the transport moves bytes and can
// time out, while the chipset speaks commands and can be refused.

struct PhPort100Device {
  uint16_t vendorId = 0;
  uint16_t productId = 0;
  uint8_t bus = 0;
  uint8_t address = 0;
  std::string product; // as the device reports itself

  // Stable enough to name a reader with, and unique while it stays plugged
  // into the same port: "054c:06c3@3.6".
  std::string id() const;
};

// USB bulk transport. Owns the libusb handle.
class PhPort100Transport {
public:
  PhPort100Transport();
  ~PhPort100Transport();

  PhPort100Transport(const PhPort100Transport &) = delete;
  PhPort100Transport &operator=(const PhPort100Transport &) = delete;

  // Every Port-100 currently attached.
  static std::vector<PhPort100Device> enumerate();

  bool open(const PhPort100Device &device);
  void close();
  bool isOpen() const;

  bool write(const std::string &frame, std::chrono::milliseconds timeout);
  // Reads one bulk packet. False on timeout or error.
  bool read(std::string &frame, std::chrono::milliseconds timeout);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// The command layer. Frames look like
//
//   00 00 FF FF FF <len:16le> <len checksum> D6 <cmd> <data...> <dcs> 00
//
// and a command is answered first with an ACK frame and then with a data frame
// carrying D7 <cmd+1>.
class PhPort100Chipset {
public:
  explicit PhPort100Chipset(PhPort100Transport &transport);

  // Soft reset, command set 1, RF off. False if the chip does not answer.
  bool initialize();
  std::string firmwareVersion();

  bool switchRf(bool on);
  // Bit rate and framing, e.g. "106A" for ISO14443A, "212F" for FeliCa.
  bool setRf(const std::string &bitrate);
  // Protocol options as (key, value) pairs; see kProtocol* below.
  bool setProtocol(const std::string &keyValuePairs);
  bool setProtocolDefaults();
  // Exchange one frame with whatever is in the field. `out` is the tag's
  // answer with the chip's status word already checked off.
  bool communicate(const std::string &data, std::chrono::milliseconds timeout,
                   std::string &out);

  // The protocol option indices, named. Only the ones activation needs.
  static constexpr uint8_t kInitialGuardTime = 0x00;
  static constexpr uint8_t kAddCrc = 0x01;
  static constexpr uint8_t kCheckCrc = 0x02;
  static constexpr uint8_t kAddParity = 0x04;
  static constexpr uint8_t kCheckParity = 0x05;
  static constexpr uint8_t kLastByteBitCount = 0x07;
  static constexpr uint8_t kAddSof = 0x09;
  static constexpr uint8_t kCheckSof = 0x0A;
  static constexpr uint8_t kAddEof = 0x0B;
  static constexpr uint8_t kCheckEof = 0x0C;

private:
  bool sendCommand(uint8_t code, const std::string &data, std::string &out);

  PhPort100Transport &_transport;
};
