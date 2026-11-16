#pragma once

#include <device/rfid/PhRfidReader.hpp>
#include "PhPort100.hpp"

#include <memory>

// A Port-100 as one of the engine's readers.
//
// Everything above the USB frames is here: turning the field on, ISO14443A
// anticollision, FeliCa polling, and Type 2 page access. The chip does none of
// it -- InCommRF exchanges one frame with whatever is in the field, and the
// sequence is the driver's job.
class PhPort100Reader : public PhRfidReader {
public:
  explicit PhPort100Reader(const PhPort100Device &device);
  ~PhPort100Reader() override;

  bool open();

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override;
  bool waitRemoval(std::chrono::milliseconds timeout) override;
  bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                  std::string &out) override;
  bool writeBlocks(int block, const std::string &data,
                   const PhRfidKeyBytes &key) override;

private:
  // One full ISO14443A activation: WUPA, then the SDD/SEL cascade.
  //
  // ⚠️ `leaveActive` decides what state the card is left in, and getting it
  // wrong is not visible until a card sits on the reader for a second. A
  // selected card is ACTIVE and answers no further wake-up, so a presence poll
  // must park it in HALT (leaveActive = false) to be able to find it again --
  // while a read has to keep it ACTIVE to talk to it at all.
  bool activateTypeA(PhRfidTag &tag, bool leaveActive);
  // Park a selected card in HALT, where the next WUPA wakes it.
  void haltTypeA();
  // FeliCa polling. The IDm is the identity; its memory needs service codes and
  // is not addressed as blocks.
  bool senseFeliCa(PhRfidTag &tag);
  // ISO14443 Type B. What My Number cards, driving licences and passports
  // speak -- and the reason a card can sit on the reader with nothing
  // happening if only Type A and FeliCa are polled.
  bool senseTypeB(PhRfidTag &tag);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
