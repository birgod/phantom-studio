#include "PhMfrc522.hpp"
#include <PhLog.hpp>
#include <PhPeripheralServer.hpp>
#include <chrono>
#include <thread>
#include <utility>

namespace {

// Registers, named as the datasheet names them.
constexpr uint8_t kCommandReg = 0x01;
constexpr uint8_t kComIrqReg = 0x04;
constexpr uint8_t kDivIrqReg = 0x05;
constexpr uint8_t kErrorReg = 0x06;
constexpr uint8_t kStatus2Reg = 0x08;
constexpr uint8_t kFifoDataReg = 0x09;
constexpr uint8_t kFifoLevelReg = 0x0A;
constexpr uint8_t kControlReg = 0x0C;
constexpr uint8_t kBitFramingReg = 0x0D;
constexpr uint8_t kCollReg = 0x0E;
constexpr uint8_t kModeReg = 0x11;
constexpr uint8_t kTxControlReg = 0x14;
constexpr uint8_t kTxAskReg = 0x15;
constexpr uint8_t kCrcResultRegH = 0x21;
constexpr uint8_t kCrcResultRegL = 0x22;
constexpr uint8_t kTModeReg = 0x2A;
constexpr uint8_t kTPrescalerReg = 0x2B;
constexpr uint8_t kTReloadRegH = 0x2C;
constexpr uint8_t kTReloadRegL = 0x2D;
constexpr uint8_t kVersionReg = 0x37;

constexpr uint8_t kCmdIdle = 0x00;
constexpr uint8_t kCmdCalcCrc = 0x03;
constexpr uint8_t kCmdTransceive = 0x0C;
constexpr uint8_t kCmdMfAuthent = 0x0E;
constexpr uint8_t kCmdSoftReset = 0x0F;

constexpr uint8_t kIrqRx = 0x20;
constexpr uint8_t kIrqIdle = 0x10;
constexpr uint8_t kIrqTimer = 0x01;
// Buffer overflow, parity, protocol: the errors that make an answer worthless.
constexpr uint8_t kErrorMask = 0x13;

constexpr uint8_t kPiccWupa = 0x52;
constexpr uint8_t kPiccHalt = 0x50;
constexpr uint8_t kPiccReadBlock = 0x30;
constexpr uint8_t kPiccWriteBlock = 0xA0;
constexpr uint8_t kPiccWritePage = 0xA2;
constexpr uint8_t kPiccAuthKeyA = 0x60;
constexpr uint8_t kPiccAuthKeyB = 0x61;

// How long to wait for the transceiver. The chip's own timer gives up well
// before this; the bound is only here so a wedged bus cannot stall the reader
// thread.
constexpr int kIrqPollAttempts = 2000;

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (int value : values)
    out += static_cast<char>(value);
  return out;
}

} // namespace

// ── SPI bus ──────────────────────────────────────────────────────────────

PhSpiMfrc522Bus::PhSpiMfrc522Bus(PhPeripheralServer &server, std::string device,
                                 int bus, int chipSelect)
    : _server(server), _device(std::move(device)), _bus(bus),
      _chipSelect(chipSelect) {
  PhSpiConfig config;
  config.bus = bus;
  config.cs = chipSelect;
  config.mode = 0;
  // The MFRC522 is specified to 10 MHz; 1 MHz is well inside it and survives
  // the jumper wires these boards are usually wired with.
  config.speedHz = 1000000;
  _acquired = _server.acquireSpi(_device, config);
}

PhSpiMfrc522Bus::~PhSpiMfrc522Bus() {
  if (_acquired)
    _server.releaseSpi(_device, _bus, _chipSelect);
}

bool PhSpiMfrc522Bus::transfer(const std::string &tx, std::string &rx) {
  return _acquired && _server.spiTransfer(_device, _bus, _chipSelect, tx, rx);
}

// ── Registers ────────────────────────────────────────────────────────────

PhMfrc522::PhMfrc522(PhMfrc522Bus &bus) : _bus(bus) {}

uint8_t PhMfrc522::readRegister(uint8_t reg) {
  // Address byte: register in bits 6..1, bit 7 set for a read. The second byte
  // clocks the answer out.
  const std::string tx = bytes({((reg << 1) & 0x7E) | 0x80, 0x00});
  std::string rx;
  if (!_bus.transfer(tx, rx) || rx.size() < 2)
    return 0;
  return static_cast<uint8_t>(rx[1]);
}

void PhMfrc522::writeRegister(uint8_t reg, uint8_t value) {
  std::string rx;
  _bus.transfer(bytes({(reg << 1) & 0x7E, value}), rx);
}

void PhMfrc522::setBits(uint8_t reg, uint8_t mask) {
  writeRegister(reg, readRegister(reg) | mask);
}

void PhMfrc522::clearBits(uint8_t reg, uint8_t mask) {
  writeRegister(reg, readRegister(reg) & static_cast<uint8_t>(~mask));
}

void PhMfrc522::writeFifo(const std::string &data) {
  for (unsigned char byte : data)
    writeRegister(kFifoDataReg, byte);
}

std::string PhMfrc522::readFifo(size_t count) {
  std::string out;
  out.reserve(count);
  for (size_t i = 0; i < count; ++i)
    out += static_cast<char>(readRegister(kFifoDataReg));
  return out;
}

uint8_t PhMfrc522::version() { return readRegister(kVersionReg); }

void PhMfrc522::antenna(bool on) {
  if (on)
    setBits(kTxControlReg, 0x03);
  else
    clearBits(kTxControlReg, 0x03);
}

bool PhMfrc522::initialize() {
  writeRegister(kCommandReg, kCmdSoftReset);
  // The reset is not instant and the chip does not say when it is done; the
  // datasheet's own recommendation is to wait.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  // Timer: 40 kHz tick, reloaded at 25 ms -- the timeout the transceiver gives
  // a card to answer.
  writeRegister(kTModeReg, 0x8D);
  writeRegister(kTPrescalerReg, 0x3E);
  writeRegister(kTReloadRegL, 30);
  writeRegister(kTReloadRegH, 0);
  writeRegister(kTxAskReg, 0x40); // 100% ASK
  writeRegister(kModeReg, 0x3D);  // CRC preset 0x6363
  antenna(true);

  const uint8_t chip = version();
  if (chip == 0x00 || chip == 0xFF) {
    PH_LOG_WARN("mfrc522: no chip answered (version register {:#04x})", chip);
    return false;
  }
  PH_LOG_INFO("mfrc522: chip version {:#04x}", chip);
  return true;
}

bool PhMfrc522::calculateCrc(const std::string &data, std::string &crc) {
  writeRegister(kCommandReg, kCmdIdle);
  writeRegister(kDivIrqReg, 0x04); // clear CRCIRq
  writeRegister(kFifoLevelReg, 0x80);
  writeFifo(data);
  writeRegister(kCommandReg, kCmdCalcCrc);

  for (int i = 0; i < kIrqPollAttempts; ++i) {
    if (readRegister(kDivIrqReg) & 0x04) {
      writeRegister(kCommandReg, kCmdIdle);
      crc = bytes({readRegister(kCrcResultRegL), readRegister(kCrcResultRegH)});
      return true;
    }
  }
  writeRegister(kCommandReg, kCmdIdle);
  return false;
}

bool PhMfrc522::runCommand(uint8_t command, const std::string &send,
                           uint8_t waitIrq) {
  writeRegister(kCommandReg, kCmdIdle);
  writeRegister(kComIrqReg, 0x7F); // clear every interrupt flag
  writeRegister(kFifoLevelReg, 0x80);
  writeFifo(send);
  writeRegister(kCommandReg, command);
  if (command == kCmdTransceive)
    setBits(kBitFramingReg, 0x80); // StartSend

  for (int i = 0; i < kIrqPollAttempts; ++i) {
    const uint8_t irq = readRegister(kComIrqReg);
    if (irq & waitIrq) {
      clearBits(kBitFramingReg, 0x80);
      return true;
    }
    if (irq & kIrqTimer) // the card never answered
      break;
  }
  clearBits(kBitFramingReg, 0x80);
  return false;
}

bool PhMfrc522::transceive(const std::string &send, uint8_t txLastBits,
                           std::string &out, uint8_t *rxLastBits) {
  writeRegister(kBitFramingReg, txLastBits & 0x07);
  if (!runCommand(kCmdTransceive, send, kIrqRx | kIrqIdle))
    return false;
  if (readRegister(kErrorReg) & kErrorMask)
    return false;

  const size_t available = readRegister(kFifoLevelReg);
  out = readFifo(available);
  if (rxLastBits)
    *rxLastBits = readRegister(kControlReg) & 0x07;
  return true;
}

// ── ISO14443A ────────────────────────────────────────────────────────────

bool PhMfrc522::wakeUp(std::string &atqa) {
  // Collisions are not masked here: a WUPA is deliberately answered by every
  // card in the field, and the cascade sorts them out afterwards.
  writeRegister(kCollReg, readRegister(kCollReg) & 0x7F);
  // A 7-bit frame -- the one exchange in the protocol that is not whole bytes.
  return transceive(bytes({kPiccWupa}), 7, atqa) && atqa.size() == 2;
}

bool PhMfrc522::select(std::string &uid, uint8_t &sak) {
  std::string collected;
  for (int level = 0; level < 3; ++level) {
    const uint8_t selectCommand =
        level == 0 ? 0x93 : (level == 1 ? 0x95 : 0x97);

    // Anticollision: ask for the whole level at once. A collision would need
    // the bit-by-bit walk; with one card on the reader there is nothing to
    // resolve, and a second card simply fails to answer cleanly.
    writeRegister(kCollReg, readRegister(kCollReg) & 0x7F);
    std::string level_uid;
    if (!transceive(bytes({selectCommand, 0x20}), 0, level_uid) ||
        level_uid.size() != 5)
      return false;

    // BCC: the four UID bytes xored together. Checking it here turns a noisy
    // read into a retry rather than into a wrong UID.
    unsigned char bcc = 0;
    for (int i = 0; i < 4; ++i)
      bcc ^= static_cast<unsigned char>(level_uid[i]);
    if (bcc != static_cast<unsigned char>(level_uid[4]))
      return false;

    std::string request = bytes({selectCommand, 0x70}) + level_uid;
    std::string crc;
    if (!calculateCrc(request, crc))
      return false;
    std::string answer;
    if (!transceive(request + crc, 0, answer) || answer.empty())
      return false;

    sak = static_cast<unsigned char>(answer[0]);
    if (sak & 0x04) {
      // Cascade tag: the first byte marks the level, the other three are UID.
      collected += level_uid.substr(1, 3);
      continue;
    }
    collected += level_uid.substr(0, 4);
    uid = collected;
    return true;
  }
  return false;
}

void PhMfrc522::halt() {
  std::string request = bytes({kPiccHalt, 0x00});
  std::string crc;
  if (!calculateCrc(request, crc))
    return;
  // HLTA is acknowledged by silence, so the timeout below is the success case
  // and there is nothing to check.
  std::string ignored;
  transceive(request + crc, 0, ignored);
}

// ── Mifare Classic ───────────────────────────────────────────────────────

bool PhMfrc522::authenticate(PhRfidKeyKind kind, const std::string &key,
                             int block, const std::string &uid) {
  if (key.size() != 6 || uid.size() < 4)
    return false;
  const uint8_t command =
      kind == PhRfidKeyKind::MifareB ? kPiccAuthKeyB : kPiccAuthKeyA;
  std::string request = bytes({command, block});
  request += key;
  // The last four bytes of the UID, whatever its length.
  request += uid.substr(uid.size() - 4, 4);

  if (!runCommand(kCmdMfAuthent, request, kIrqIdle))
    return false;
  // Crypto1 is on only if the card accepted the key.
  return (readRegister(kStatus2Reg) & 0x08) != 0;
}

void PhMfrc522::stopCrypto() { clearBits(kStatus2Reg, 0x08); }

bool PhMfrc522::readBlock(int block, std::string &out) {
  std::string request = bytes({kPiccReadBlock, block});
  std::string crc;
  if (!calculateCrc(request, crc))
    return false;
  std::string answer;
  // Sixteen data bytes and the card's own CRC.
  if (!transceive(request + crc, 0, answer) || answer.size() < 18)
    return false;
  out = answer.substr(0, 16);
  return true;
}

bool PhMfrc522::writeBlock(int block, const std::string &data) {
  if (data.size() != 16)
    return false;
  // Two stages: the card acknowledges the command, then the payload.
  std::string request = bytes({kPiccWriteBlock, block});
  std::string crc;
  if (!calculateCrc(request, crc))
    return false;
  std::string ack;
  uint8_t ackBits = 0;
  if (!transceive(request + crc, 0, ack, &ackBits) || ack.empty() ||
      (static_cast<unsigned char>(ack[0]) & 0x0F) != 0x0A)
    return false;

  if (!calculateCrc(data, crc))
    return false;
  if (!transceive(data + crc, 0, ack, &ackBits) || ack.empty() ||
      (static_cast<unsigned char>(ack[0]) & 0x0F) != 0x0A)
    return false;
  return true;
}

// ── Type 2 ───────────────────────────────────────────────────────────────

bool PhMfrc522::readPages(int page, std::string &out) {
  // READ always returns four pages whatever is asked for.
  return readBlock(page, out);
}

bool PhMfrc522::writePage(int page, const std::string &data) {
  if (data.size() != 4)
    return false;
  // A Type 2 WRITE carries its four bytes in the same frame, unlike Classic.
  std::string request = bytes({kPiccWritePage, page}) + data;
  std::string crc;
  if (!calculateCrc(request, crc))
    return false;
  std::string ack;
  uint8_t ackBits = 0;
  return transceive(request + crc, 0, ack, &ackBits) && !ack.empty() &&
         (static_cast<unsigned char>(ack[0]) & 0x0F) == 0x0A;
}
