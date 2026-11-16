#pragma once

#include <device/rfid/PhRfid.hpp>

#include <cstdint>
#include <memory>
#include <string>

class PhPinAccess;

// NXP MFRC522 -- the red breakout board wired to an SPI header.
//
// Where the Port-100 answers whole commands ("sense for a Type A target"), this
// chip is a register file and a 64-byte FIFO: the driver writes the frame,
// starts the transceiver, waits on an interrupt flag and reads the answer back.
// So the ISO14443A sequence is the same one, expressed a layer lower.

// How the chip's registers are reached. Abstract so the protocol above it can
// be exercised against something other than a soldered board -- an SPI header
// is not available on every machine, and the part worth testing is the
// sequence, not the wire.
class PhMfrc522Bus {
public:
  virtual ~PhMfrc522Bus() = default;
  // Full duplex: `rx` comes back the same length as `tx`.
  virtual bool transfer(const std::string &tx, std::string &rx) = 0;
};

// The real thing: an SPI bus claimed from a pin header device. `pins` is that
// header's access -- a machine can have more than one header, and bus 0 on
// each is a different bus, so a chip is only located once both are said.
class PhSpiMfrc522Bus : public PhMfrc522Bus {
public:
  PhSpiMfrc522Bus(std::shared_ptr<PhPinAccess> pins, int bus, int chipSelect);
  ~PhSpiMfrc522Bus() override;

  // Whether the bus was claimed: false when the header has no such bus or
  // something else holds it.
  bool isOpen() const { return _acquired; }

  bool transfer(const std::string &tx, std::string &rx) override;

private:
  std::shared_ptr<PhPinAccess> _pins;
  int _bus;
  int _chipSelect;
  bool _acquired = false;
};

// Register and command layer.
class PhMfrc522 {
public:
  explicit PhMfrc522(PhMfrc522Bus &bus);

  // Soft reset, timer and modulation defaults, antenna on. False when the chip
  // does not answer.
  bool initialize();
  // 0x91 / 0x92 on a genuine MFRC522, 0x88 / 0x12 on the clones in
  // circulation. 0x00 and 0xFF mean nothing answered.
  uint8_t version();
  void antenna(bool on);

  // ── ISO14443A ──────────────────────────────────────────────────────────
  // WUPA rather than REQA, for the same reason as every other reader here: it
  // wakes a card parked in HALT, which is where a presence poll leaves one.
  bool wakeUp(std::string &atqa);
  // The SDD/SEL cascade. `uid` comes back 4, 7 or 10 bytes; `sak` says what
  // kind of card answered.
  bool select(std::string &uid, uint8_t &sak);
  void halt();

  // ── Mifare Classic ─────────────────────────────────────────────────────
  // Crypto1 lives in the chip, so unlike the Port-100 this one can do it.
  // `key` is six bytes; `uid` is the four bytes the cascade ended on.
  bool authenticate(PhRfidKeyKind kind, const std::string &key, int block,
                    const std::string &uid);
  void stopCrypto();
  bool readBlock(int block, std::string &out);
  bool writeBlock(int block, const std::string &data);

  // ── Type 2 (NTAG / Ultralight) ─────────────────────────────────────────
  bool readPages(int page, std::string &out); // four pages, 16 bytes
  bool writePage(int page, const std::string &data);

private:
  uint8_t readRegister(uint8_t reg);
  void writeRegister(uint8_t reg, uint8_t value);
  void setBits(uint8_t reg, uint8_t mask);
  void clearBits(uint8_t reg, uint8_t mask);
  void writeFifo(const std::string &data);
  std::string readFifo(size_t count);

  bool calculateCrc(const std::string &data, std::string &crc);
  // Send `send` and collect the answer. `txLastBits` is how many bits of the
  // final byte are meant (0 = all eight), which is what makes a 7-bit WUPA
  // possible at all.
  bool transceive(const std::string &send, uint8_t txLastBits, std::string &out,
                  uint8_t *rxLastBits = nullptr);
  // A command that ends in IdleIRq rather than an answer (MFAuthent).
  bool runCommand(uint8_t command, const std::string &send, uint8_t waitIrq);

  PhMfrc522Bus &_bus;
};
