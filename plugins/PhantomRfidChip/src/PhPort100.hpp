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
  // Only for finding the device again within one enumeration: the address
  // changes every time it is plugged in.
  uint8_t bus = 0;
  uint8_t address = 0;
  std::string product; // as the device reports itself
  // The unit's serial number ("0876716"). Empty when it could not be read (no
  // permission to open it) or when another attached unit reports the same one.
  std::string serial;
  // Where it is plugged in, as the kernel names it: bus, then the port at each
  // hub ("3-7.4"). The same for as long as the cabling stays.
  std::string port;

  // What a reader asset stores. The serial when there is one -- the reader
  // keeps its name wherever it is plugged in: "054c:06c3/0876716". Otherwise
  // the port: "054c:06c3@3-7.4".
  std::string id() const;
  std::string portId() const;
  // Whether `id` names this unit: by its serial or by its port. Either is
  // accepted, so a reader can also be tied to a socket (swap a broken unit and
  // the asset carries on) by typing the port form.
  bool isNamedBy(const std::string &id) const;
};

// Clear the serial of every unit that shares it with another, so those fall
// back to their ports rather than two readers answering to one name.
void phPort100DropSharedSerials(std::vector<PhPort100Device> &devices);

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
