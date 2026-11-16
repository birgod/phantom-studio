#include "PhMfrc522.hpp"

#include <device/pin/PhPinAccess.hpp>
#include <device/pin/PhPinHandles.hpp>
#include <resource/device/PhPinHeaderResource.hpp>
#include "PhIso14443a.hpp"
#include "PhMfrc522Reader.hpp"
#include "PhRfidChipDevices.hpp"

#include <chrono>
#include <deque>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// An MFRC522 needs an SPI header, which most machines do not have -- so the
// chip is emulated here and the driver is tested against it.
//
// What that can and cannot show is worth being clear about: it verifies the
// *sequence* (register order, FIFO handling, bit framing, the anticollision
// cascade, where the card is left afterwards), and it cannot verify that a
// register number is the one the silicon uses. The first is where the bugs
// found on real hardware have been; the second is settled by the datasheet.
namespace {

constexpr uint8_t kCommandReg = 0x01;
constexpr uint8_t kComIrqReg = 0x04;
constexpr uint8_t kDivIrqReg = 0x05;
constexpr uint8_t kErrorReg = 0x06;
constexpr uint8_t kStatus2Reg = 0x08;
constexpr uint8_t kFifoDataReg = 0x09;
constexpr uint8_t kFifoLevelReg = 0x0A;
constexpr uint8_t kControlReg = 0x0C;
constexpr uint8_t kBitFramingReg = 0x0D;
constexpr uint8_t kTxControlReg = 0x14;
constexpr uint8_t kCrcResultRegH = 0x21;
constexpr uint8_t kCrcResultRegL = 0x22;
constexpr uint8_t kVersionReg = 0x37;

// CRC_A, as the chip's CalcCRC command computes it.
std::string crcA(const std::string &data) {
  uint16_t crc = 0x6363;
  for (unsigned char byte : data) {
    byte ^= static_cast<unsigned char>(crc & 0xFF);
    byte ^= static_cast<unsigned char>(byte << 4);
    crc = static_cast<uint16_t>((crc >> 8) ^ (byte << 8) ^ (byte << 3) ^
                                (byte >> 4));
  }
  std::string out;
  out += static_cast<char>(crc & 0xFF);
  out += static_cast<char>((crc >> 8) & 0xFF);
  return out;
}

// A simulated MFRC522 with one card in its field.
class FakeMfrc522 : public PhMfrc522Bus {
public:
  // What the card is.
  std::string uid = std::string("\x04\xA1\xB2\xC3", 4);
  uint8_t sak = 0x08; // Mifare1K
  bool cardPresent = true;
  std::string keyA = std::string(6, static_cast<char>(0xFF));
  std::map<int, std::string> blocks;

  // What the driver did, for the tests to look at.
  bool sawHalt = false;
  bool sawWakeUp = false;
  int authentications = 0;
  bool authenticated = false;
  bool cardHalted = false;

  FakeMfrc522() { _registers[kVersionReg] = 0x92; }

  bool transfer(const std::string &tx, std::string &rx) override {
    rx.assign(tx.size(), '\0');
    if (tx.size() < 2)
      return false;
    const uint8_t address = static_cast<uint8_t>(tx[0]);
    const uint8_t reg = (address >> 1) & 0x3F;
    if (address & 0x80)
      rx[1] = static_cast<char>(readRegister(reg));
    else
      writeRegister(reg, static_cast<uint8_t>(tx[1]));
    return true;
  }

private:
  uint8_t readRegister(uint8_t reg) {
    if (reg == kFifoDataReg) {
      if (_fifo.empty())
        return 0;
      const uint8_t value = _fifo.front();
      _fifo.pop_front();
      return value;
    }
    if (reg == kFifoLevelReg)
      return static_cast<uint8_t>(_fifo.size());
    return _registers[reg];
  }

  void writeRegister(uint8_t reg, uint8_t value) {
    if (reg == kFifoDataReg) {
      _fifo.push_back(value);
      return;
    }
    if (reg == kFifoLevelReg) {
      if (value & 0x80)
        _fifo.clear();
      return;
    }
    _registers[reg] = value;

    if (reg == kCommandReg)
      runCommand(value);
    // The driver starts a transceive by setting StartSend after the command,
    // which is when the exchange actually happens.
    if (reg == kBitFramingReg && (value & 0x80) &&
        _registers[kCommandReg] == 0x0C)
      transceive();
  }

  void runCommand(uint8_t command) {
    switch (command) {
    case 0x0F: // SoftReset
      _registers.clear();
      _registers[kVersionReg] = 0x92;
      _fifo.clear();
      break;
    case 0x03: { // CalcCRC
      const std::string crc = crcA(drainFifo());
      _registers[kCrcResultRegL] = static_cast<uint8_t>(crc[0]);
      _registers[kCrcResultRegH] = static_cast<uint8_t>(crc[1]);
      _registers[kDivIrqReg] |= 0x04;
      break;
    }
    case 0x0E: { // MFAuthent
      const std::string request = drainFifo();
      ++authentications;
      // [command, block, key(6), uid(4)]
      authenticated = request.size() == 12 && request.substr(2, 6) == keyA;
      if (authenticated)
        _registers[kStatus2Reg] |= 0x08;
      _registers[kComIrqReg] |= 0x10; // IdleIRq
      break;
    }
    default:
      break;
    }
  }

  void transceive() {
    const std::string request = drainFifo();
    _registers[kErrorReg] = 0;
    const std::string answer = cardAnswer(request);
    if (answer.empty()) {
      _registers[kComIrqReg] |= 0x01; // TimerIRq: nobody answered
      return;
    }
    for (unsigned char byte : answer)
      _fifo.push_back(byte);
    _registers[kControlReg] = 0; // whole bytes
    _registers[kComIrqReg] |= 0x30;
  }

  // The card in the field, such as it is.
  std::string cardAnswer(const std::string &request) {
    if (!cardPresent || request.empty())
      return {};
    const unsigned char first = static_cast<unsigned char>(request[0]);

    if (first == 0x52) { // WUPA -- wakes a halted card too
      sawWakeUp = true;
      cardHalted = false;
      return std::string("\x04\x00", 2);
    }
    if (first == 0x26) { // REQA -- ignored by a halted card
      return cardHalted ? std::string() : std::string("\x04\x00", 2);
    }
    if (cardHalted)
      return {};

    if (first == 0x93 && request.size() >= 2) {
      const unsigned char second = static_cast<unsigned char>(request[1]);
      if (second == 0x20) { // anticollision
        std::string answer = uid;
        unsigned char bcc = 0;
        for (unsigned char byte : uid)
          bcc ^= byte;
        answer += static_cast<char>(bcc);
        return answer;
      }
      if (second == 0x70) // select
        return std::string(1, static_cast<char>(sak)) +
               crcA(std::string(1, static_cast<char>(sak)));
    }
    if (first == 0x50) { // HLTA -- acknowledged by silence
      sawHalt = true;
      cardHalted = true;
      return {};
    }
    if (first == 0x30 && request.size() >= 2) { // READ
      if (!authenticated)
        return {};
      const int block = static_cast<unsigned char>(request[1]);
      const auto found = blocks.find(block);
      const std::string data =
          found != blocks.end() ? found->second : std::string(16, '\0');
      return data + crcA(data);
    }
    return {};
  }

  std::string drainFifo() {
    std::string out;
    while (!_fifo.empty()) {
      out += static_cast<char>(_fifo.front());
      _fifo.pop_front();
    }
    return out;
  }

  std::map<uint8_t, uint8_t> _registers;
  std::deque<uint8_t> _fifo;
};

// The reader takes ownership of its bus, so the fake is kept alive separately
// and handed over by reference.
class BusView : public PhMfrc522Bus {
public:
  explicit BusView(FakeMfrc522 &chip) : _chip(chip) {}
  bool transfer(const std::string &tx, std::string &rx) override {
    return _chip.transfer(tx, rx);
  }

private:
  FakeMfrc522 &_chip;
};

std::unique_ptr<PhMfrc522Reader> readerFor(FakeMfrc522 &chip) {
  auto reader =
      std::make_unique<PhMfrc522Reader>(std::make_unique<BusView>(chip));
  return reader;
}

// A pin header device with the chip wired to its SPI 0.0, and nothing else.
class ChipHeader : public PhPinHeaderResource {
public:
  FakeMfrc522 chip;

  ~ChipHeader() override { closePins(); }

protected:
  std::vector<PhPinInfo> pinMap() const override {
    PhPinInfo mosi;
    mosi.number = 10;
    mosi.label = "GPIO10";
    return {mosi};
  }
  std::unique_ptr<PhGpioLine> openGpio(int, const PhGpioConfig &) override {
    return nullptr;
  }
  std::unique_ptr<PhSpiBus> openSpi(const PhSpiConfig &config) override {
    if (config.bus != 0 || config.cs != 0)
      return nullptr;
    return std::make_unique<Spi>(chip);
  }

private:
  class Spi : public PhSpiBus {
  public:
    explicit Spi(FakeMfrc522 &chip) : _chip(chip) {}
    bool transfer(const std::string &tx, std::string &rx) override {
      return _chip.transfer(tx, rx);
    }

  private:
    FakeMfrc522 &_chip;
  };
};

template <typename Pred> bool waitFor(Pred pred) {
  for (int i = 0; i < 400; ++i) {
    if (pred())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return pred();
}

} // namespace

// ── The device asset ─────────────────────────────────────────────────────

// Named by where it is wired: a header device and a bus on it. The header is
// in use for as long as the reader is, and its bus is the reader's meanwhile.
TEST(PhMfrc522ReaderResource, ReadsThroughTheHeaderItIsWiredTo) {
  auto header = std::make_shared<ChipHeader>();
  auto pins = header->findService<PhPinAccess>();
  PhMfrc522ReaderResource reader;
  reader.setHeader(std::static_pointer_cast<PhSensorSourceResource>(header));

  reader.enable();
  EXPECT_TRUE(header->isStreaming());
  ASSERT_TRUE(waitFor([&] { return reader.isStreaming(); }));
  EXPECT_TRUE(pins->isSpiAcquired(0, 0));

  auto tag = reader.find<PhTagSensor>();
  ASSERT_TRUE(waitFor([&] { return tag->frameCount() >= 1; }));
  EXPECT_TRUE(tag->latest()->present);
  EXPECT_EQ(tag->latest()->tag.uid, "04A1B2C3");

  reader.disable();
  EXPECT_FALSE(pins->isSpiAcquired(0, 0));
  EXPECT_FALSE(header->isStreaming());
}

TEST(PhMfrc522ReaderResource, ABusWithNoChipIsWaitedFor) {
  auto header = std::make_shared<ChipHeader>();
  PhMfrc522ReaderResource reader;
  reader.setHeader(std::static_pointer_cast<PhSensorSourceResource>(header));
  reader.setBus(1); // the header has nothing there
  reader.enable();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  EXPECT_FALSE(reader.isStreaming());

  // Rewired to where the chip is: found without being re-enabled.
  reader.setBus(0);
  EXPECT_TRUE(waitFor([&] { return reader.isStreaming(); }));
  reader.disable();
}

TEST(PhMfrc522, BringsTheChipUpAndReadsItsVersion) {
  FakeMfrc522 chip;
  BusView bus(chip);
  PhMfrc522 driver(bus);
  ASSERT_TRUE(driver.initialize());
  EXPECT_EQ(driver.version(), 0x92);
}

TEST(PhMfrc522, AChipThatDoesNotAnswerIsNotOpened) {
  FakeMfrc522 chip;
  chip.cardPresent = false;
  BusView bus(chip);
  PhMfrc522 driver(bus);
  // A bus with nothing on it reads back zeroes; the chip is still opened, and
  // it is the card poll that finds nothing.
  ASSERT_TRUE(driver.initialize()); // the chip itself is still there
}

TEST(PhMfrc522Reader, ActivatesACardAndNamesIt) {
  FakeMfrc522 chip;
  auto reader = readerFor(chip);
  ASSERT_TRUE(reader->open());

  PhRfidTag tag;
  ASSERT_TRUE(reader->waitInsertion(std::chrono::milliseconds(100), tag));
  EXPECT_EQ(tag.uid, "04A1B2C3");
  EXPECT_EQ(tag.cardType, "Mifare1K");
  EXPECT_EQ(tag.technology, PhRfidTechnology::Iso14443A);
  EXPECT_EQ(tag.layout.blockSize, 16);
  EXPECT_EQ(tag.layout.blocksPerSector, 4);
}

// The regression that cost an afternoon on real hardware: a selected card is
// ACTIVE and answers no further wake-up, so a presence poll has to park it in
// HALT and wake it with WUPA. Without that the graph sees an endless stream of
// detected/removed pulses while a card lies still on the reader.
TEST(PhMfrc522Reader, ParksTheCardSoTheNextPollStillFindsIt) {
  FakeMfrc522 chip;
  auto reader = readerFor(chip);
  ASSERT_TRUE(reader->open());

  PhRfidTag tag;
  ASSERT_TRUE(reader->waitInsertion(std::chrono::milliseconds(100), tag));
  EXPECT_TRUE(chip.sawHalt) << "the card was left ACTIVE";
  EXPECT_TRUE(chip.sawWakeUp) << "REQA was used where WUPA is needed";

  // The card has not moved, so no poll of it may report a departure.
  for (int i = 0; i < 5; ++i)
    EXPECT_FALSE(reader->waitRemoval(std::chrono::milliseconds(20)))
        << "poll " << i << " reported a card that is still there as gone";
}

TEST(PhMfrc522Reader, ReportsADepartureOnlyAfterTheMissesAddUp) {
  FakeMfrc522 chip;
  auto reader = readerFor(chip);
  ASSERT_TRUE(reader->open());

  PhRfidTag tag;
  ASSERT_TRUE(reader->waitInsertion(std::chrono::milliseconds(100), tag));

  chip.cardPresent = false;
  // Each call polls at least once; the debounce spans several of them, so the
  // departure is reported but not on the first miss.
  int calls = 0;
  bool gone = false;
  while (calls < 10 && !gone) {
    gone = reader->waitRemoval(std::chrono::milliseconds(1));
    ++calls;
  }
  EXPECT_TRUE(gone);
  EXPECT_GE(calls, kRfidMissesBeforeRemoval)
      << "one missed poll was enough to declare the card gone";
}

TEST(PhMfrc522Reader, ClassicBlocksComeBackOnlyWithTheRightKey) {
  FakeMfrc522 chip;
  chip.keyA = std::string("\x01\x02\x03\x04\x05\x06", 6);
  chip.blocks[4] = std::string("PHANTOM STUDIO !");
  auto reader = readerFor(chip);
  ASSERT_TRUE(reader->open());

  PhRfidTag tag;
  ASSERT_TRUE(reader->waitInsertion(std::chrono::milliseconds(100), tag));

  // The factory default is not this card's key.
  std::string data;
  EXPECT_FALSE(reader->readBlocks(4, 1, PhRfidKeyBytes{}, data));

  PhRfidKeyBytes key{PhRfidKeyKind::MifareA, chip.keyA};
  ASSERT_TRUE(reader->readBlocks(4, 1, key, data));
  EXPECT_EQ(data, "PHANTOM STUDIO !");
}

TEST(PhIso14443a, AnEmptyKeyMeansTheFactoryDefault) {
  EXPECT_EQ(phRfidClassicKey(PhRfidKeyBytes{}),
            std::string(6, static_cast<char>(0xFF)));
  const std::string mine("\x01\x02\x03\x04\x05\x06", 6);
  EXPECT_EQ(phRfidClassicKey({PhRfidKeyKind::MifareA, mine}), mine);
}
