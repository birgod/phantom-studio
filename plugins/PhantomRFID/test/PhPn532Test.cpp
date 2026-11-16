#include "PhPn532.hpp"

#include <deque>
#include <string>

#include <gtest/gtest.h>

// The PN532's framing and command sequence, tested against a scripted chip.
// Both halves are worth pinning: the frames are a published format with known
// byte sequences, and the sequence around a card is where the bugs have been.
namespace {

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (int value : values)
    out += static_cast<char>(value);
  return out;
}

// Wrap a payload the way the chip would when answering.
std::string chipFrame(const std::string &payload) {
  return phPn532BuildFrame(payload);
}

const std::string kAck("\x00\x00\xFF\x00\xFF\x00", 6);

// Answers commands the way a PN532 with one Mifare card in its field would.
class ScriptedPn532 : public PhPn532Transport {
public:
  std::string uid = std::string("\x04\xA1\xB2\xC3", 4);
  uint8_t sak = 0x08;
  bool cardPresent = true;
  bool answerFirmware = true;
  int releases = 0;
  int listings = 0;

  bool send(const std::string &frame) override {
    // Payload starts after preamble(1) + start(3) + length(2).
    if (frame.size() < 8)
      return false;
    const uint8_t length = static_cast<uint8_t>(frame[4]);
    const std::string payload = frame.substr(6, length);
    if (payload.size() < 2)
      return false;
    const uint8_t command = static_cast<unsigned char>(payload[1]);

    _out += kAck;
    switch (command) {
    case 0x02: // GetFirmwareVersion
      if (answerFirmware)
        _out += chipFrame(bytes({0xD5, 0x03, 0x32, 0x01, 0x06, 0x07}));
      break;
    case 0x14: // SAMConfiguration
      _out += chipFrame(bytes({0xD5, 0x15}));
      break;
    case 0x4A: { // InListPassiveTarget
      ++listings;
      if (!cardPresent) {
        _out += chipFrame(bytes({0xD5, 0x4B, 0x00})); // no targets
        break;
      }
      std::string answer = bytes({0xD5, 0x4B, 0x01, 0x01, 0x00, 0x04, sak,
                                  static_cast<int>(uid.size())});
      answer += uid;
      _out += chipFrame(answer);
      break;
    }
    case 0x52: // InRelease
      ++releases;
      _out += chipFrame(bytes({0xD5, 0x53, 0x00}));
      break;
    case 0x40: { // InDataExchange
      const std::string data = payload.substr(3);
      std::string answer = bytes({0xD5, 0x41, 0x00});
      if (!data.empty() && static_cast<unsigned char>(data[0]) == 0x30)
        answer += std::string(16, 'Z');
      _out += chipFrame(answer);
      break;
    }
    default:
      break;
    }
    return true;
  }

  bool drain(std::string &into) override {
    into += _out;
    _out.clear();
    return true;
  }

private:
  std::string _out;
};

} // namespace

TEST(PhPn532Frame, BuildsTheFrameTheDatasheetShows) {
  // GetFirmwareVersion is the canonical example, and every byte of it is
  // determined: length, its complement, the payload, and the data checksum.
  const std::string frame = phPn532BuildFrame(bytes({0xD4, 0x02}));
  EXPECT_EQ(frame, bytes({0x00, 0x00, 0x00, 0xFF, 0x02, 0xFE, 0xD4, 0x02, 0x2A,
                          0x00}));
}

TEST(PhPn532Frame, RecognisesAcknowledgements) {
  std::string buffer = kAck;
  std::string payload;
  EXPECT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::Ack);
  EXPECT_TRUE(buffer.empty());

  buffer = std::string("\x00\x00\xFF\xFF\x00\x00", 6);
  EXPECT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::Nack);
}

TEST(PhPn532Frame, ReadsADataFrameBack) {
  std::string buffer = chipFrame(bytes({0xD5, 0x03, 0x32, 0x01, 0x06, 0x07}));
  std::string payload;
  ASSERT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::Data);
  EXPECT_EQ(payload, bytes({0xD5, 0x03, 0x32, 0x01, 0x06, 0x07}));
  EXPECT_TRUE(buffer.empty());
}

TEST(PhPn532Frame, WaitsForTheRestOfASplitFrame) {
  const std::string whole =
      chipFrame(bytes({0xD5, 0x03, 0x32, 0x01, 0x06, 0x07}));
  std::string buffer = whole.substr(0, 5);
  std::string payload;
  EXPECT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::None);
  buffer += whole.substr(5);
  EXPECT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::Data);
}

TEST(PhPn532Frame, DropsAFrameWhoseChecksumsDisagree) {
  std::string buffer = chipFrame(bytes({0xD5, 0x03, 0x32}));
  buffer[buffer.size() - 2] ^= 0xFF; // corrupt the data checksum
  std::string payload;
  EXPECT_NE(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::Data);
}

TEST(PhPn532Frame, KeepsAPartialOpeningAcrossReads) {
  // A read can end in the middle of 00 00 FF; throwing those bytes away would
  // lose the frame behind them.
  std::string buffer("\x00\x00", 2);
  std::string payload;
  EXPECT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::None);
  buffer += std::string("\xFF\x00\xFF\x00", 4);
  EXPECT_EQ(phPn532TakeFrame(buffer, payload), PhPn532FrameKind::Ack);
}

TEST(PhPn532, AsksTheChipWhoItIs) {
  ScriptedPn532 chip;
  PhPn532 driver(chip);
  EXPECT_EQ(driver.firmwareVersion(), "1.6");
  EXPECT_TRUE(driver.configureSam());
}

TEST(PhPn532, SaysNothingWhenNothingIsListening) {
  ScriptedPn532 chip;
  chip.answerFirmware = false;
  PhPn532 driver(chip);
  // A port with no PN532 on it must not hang: the answer is an empty version,
  // and it has to arrive quickly enough to probe several ports.
  const auto started = std::chrono::steady_clock::now();
  EXPECT_TRUE(driver.firmwareVersion().empty());
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::seconds(2));
}

TEST(PhPn532Reader, ActivatesACardAndNamesIt) {
  auto owned = std::make_unique<ScriptedPn532>();
  ScriptedPn532 &chip = *owned;
  PhPn532Reader reader(std::move(owned));
  ASSERT_TRUE(reader.open());

  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(300), tag));
  EXPECT_EQ(tag.uid, "04A1B2C3");
  EXPECT_EQ(tag.cardType, "Mifare1K");
  EXPECT_GT(chip.releases, 0) << "the target was left selected";
}

// The lesson from the MFRC522 and the Port-100, in this chip's terms: a target
// the reader still holds is not found by the next poll.
TEST(PhPn532Reader, ReleasesTheTargetSoTheNextPollStillFindsIt) {
  auto owned = std::make_unique<ScriptedPn532>();
  ScriptedPn532 &chip = *owned;
  PhPn532Reader reader(std::move(owned));
  ASSERT_TRUE(reader.open());

  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(300), tag));
  for (int i = 0; i < 5; ++i)
    EXPECT_FALSE(reader.waitRemoval(std::chrono::milliseconds(20)))
        << "poll " << i << " reported a card that is still there as gone";
  EXPECT_EQ(chip.releases, chip.listings)
      << "every successful listing must be released";
}

TEST(PhPn532Reader, ReportsADepartureAfterTheMissesAddUp) {
  auto owned = std::make_unique<ScriptedPn532>();
  ScriptedPn532 &chip = *owned;
  PhPn532Reader reader(std::move(owned));
  ASSERT_TRUE(reader.open());

  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(300), tag));

  chip.cardPresent = false;
  int calls = 0;
  bool gone = false;
  while (calls < 10 && !gone) {
    gone = reader.waitRemoval(std::chrono::milliseconds(1));
    ++calls;
  }
  EXPECT_TRUE(gone);
}

TEST(PhPn532Reader, ReadsClassicBlocksThroughTheChipsCrypto) {
  auto owned = std::make_unique<ScriptedPn532>();
  PhPn532Reader reader(std::move(owned));
  ASSERT_TRUE(reader.open());

  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(300), tag));

  std::string data;
  ASSERT_TRUE(reader.readBlocks(4, 1, PhRfidKeyBytes{}, data));
  EXPECT_EQ(data, std::string(16, 'Z'));
}
