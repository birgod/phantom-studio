#pragma once

#include <device/rfid/PhRfidReader.hpp>
#include "PhMfrc522.hpp"

#include <memory>

// An MFRC522 as one of the engine's readers.
//
// The shape is the Port-100's, and deliberately so: poll, park the card in
// HALT, debounce the departure. What differs is only how a frame reaches the
// card. Unlike the Port-100 this chip carries Crypto1, so Mifare Classic
// blocks are readable here and are not there.
class PhMfrc522Reader : public PhRfidReader {
public:
  // Takes the bus so a test can drive the sequence without an SPI header.
  PhMfrc522Reader(std::unique_ptr<PhMfrc522Bus> bus);
  ~PhMfrc522Reader() override;

  bool open();

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override;
  bool waitRemoval(std::chrono::milliseconds timeout) override;
  bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                  std::string &out) override;
  bool writeBlocks(int block, const std::string &data,
                   const PhRfidKeyBytes &key) override;

private:
  // Wake, select, and describe. `leaveActive` decides whether the card is left
  // talking or parked in HALT -- see PhPort100Reader for why that matters.
  bool activate(PhRfidTag &tag, bool leaveActive);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
