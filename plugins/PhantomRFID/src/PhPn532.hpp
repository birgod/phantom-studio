#pragma once

#include <device/rfid/PhRfidReader.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

class PhSerialServer;

// NXP PN532 -- the other NFC controller everyone has, on a UART.
//
// Between the two extremes here: unlike the MFRC522 it takes whole commands
// ("list passive targets") rather than a register at a time, and unlike the
// RDM6300 it answers when asked. Its frames are cousins of the Port-100's --
// same house, same 00 00 FF opening, same ACK -- which is not a coincidence.
//
//   00 00 FF LEN LCS  D4 <command> <data...>  DCS 00
//                     \__ TFI: D4 to the chip, D5 back __/

// What arrived. A command is answered first with an ACK and then, once the
// chip has actually done the thing, with a data frame.
enum class PhPn532FrameKind {
  None, // nothing complete in the buffer yet
  Ack,
  Nack,
  Data,
};

// Wrap a payload (TFI first) in a frame the chip will accept.
std::string phPn532BuildFrame(const std::string &payload);

// Take the first complete frame out of `buffer`, consuming it. `payload` is
// filled for a data frame. Rubbish before a frame is discarded, and a frame
// whose checksums do not agree is dropped rather than believed.
PhPn532FrameKind phPn532TakeFrame(std::string &buffer, std::string &payload);

// How frames reach the chip. Abstract for the same reason as everywhere else
// here: the sequence is what is worth testing, and a UART is not always to
// hand. I2C and SPI would be further implementations, not a different driver.
class PhPn532Transport {
public:
  virtual ~PhPn532Transport() = default;
  virtual bool send(const std::string &frame) = 0;
  // Append whatever has arrived. False on a dead port.
  virtual bool drain(std::string &into) = 0;
};

class PhSerialPn532Transport : public PhPn532Transport {
public:
  PhSerialPn532Transport(PhSerialServer &server, std::string path);
  ~PhSerialPn532Transport() override;

  bool open();
  bool send(const std::string &frame) override;
  bool drain(std::string &into) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// Command layer.
class PhPn532 {
public:
  explicit PhPn532(PhPn532Transport &transport);

  // Firmware version as "1.6", or empty when nothing answered. Cheap enough to
  // be the probe that decides whether a port has a PN532 on it.
  std::string firmwareVersion();
  // The security-module setting every board needs before it will poll. Normal
  // mode, no SAM.
  bool configureSam();

  // One round of polling for a 106 kbps Type A target. False when the field is
  // empty. `uid` and `sak` describe what answered.
  bool listPassiveTarget(std::chrono::milliseconds timeout, std::string &uid,
                         uint8_t &sak);
  // Deselect and release the target, which parks it where the next poll can
  // find it again.
  bool release();

  // Send an application command to the selected target and collect its answer.
  bool exchange(const std::string &data, std::chrono::milliseconds timeout,
                std::string &out);

private:
  bool command(uint8_t code, const std::string &data,
               std::chrono::milliseconds timeout, std::string &response);

  PhPn532Transport &_transport;
  std::string _buffer;
  uint8_t _target = 1;
};

class PhPn532Reader : public PhRfidReader {
public:
  explicit PhPn532Reader(std::unique_ptr<PhPn532Transport> transport);
  ~PhPn532Reader() override;

  bool open();

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override;
  bool waitRemoval(std::chrono::milliseconds timeout) override;
  bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                  std::string &out) override;
  bool writeBlocks(int block, const std::string &data,
                   const PhRfidKeyBytes &key) override;

private:
  bool activate(PhRfidTag &tag);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
