#include "PhRdm6300.hpp"

#include <chrono>
#include <cstdio>
#include <deque>
#include <string>

#include <gtest/gtest.h>

// The RDM6300 is the one backend that can be tested completely without
// hardware: it neither answers nor is addressed, so all there is to get right
// is the framing and when a silence counts as a departure.
namespace {

// A frame as the module sends it: STX, the five identity bytes as hex, the
// checksum as hex, ETX.
std::string frameFor(std::initializer_list<int> identity) {
  std::string hex;
  unsigned char checksum = 0;
  for (int value : identity) {
    char pair[3];
    std::snprintf(pair, sizeof(pair), "%02X", value & 0xFF);
    hex += pair;
    checksum ^= static_cast<unsigned char>(value);
  }
  char check[3];
  std::snprintf(check, sizeof(check), "%02X", checksum);
  return std::string("\x02") + hex + check + std::string("\x03");
}

// Hands out whatever it has been given, in the chunks it was given.
class ScriptedSource : public PhRdm6300Source {
public:
  std::deque<std::string> chunks;
  bool alive = true;

  bool drain(std::string &into) override {
    if (!chunks.empty()) {
      into += chunks.front();
      chunks.pop_front();
    }
    return alive;
  }
};

} // namespace

TEST(PhRdm6300, ReadsAWholeFrame) {
  std::string buffer = frameFor({0x01, 0x0A, 0x0B, 0x0C, 0x0D});
  PhRdm6300Frame frame;
  ASSERT_TRUE(phRdm6300TakeFrame(buffer, frame));
  EXPECT_EQ(frame.uid, "010A0B0C0D");
  EXPECT_TRUE(buffer.empty()) << "the frame was not consumed";
}

TEST(PhRdm6300, WaitsForTheRestOfASplitFrame) {
  const std::string whole = frameFor({0x77, 0x00, 0x12, 0x34, 0x56});
  std::string buffer = whole.substr(0, 6);
  PhRdm6300Frame frame;
  EXPECT_FALSE(phRdm6300TakeFrame(buffer, frame));
  EXPECT_EQ(buffer.size(), 6u) << "a partial frame must be kept";

  buffer += whole.substr(6);
  ASSERT_TRUE(phRdm6300TakeFrame(buffer, frame));
  EXPECT_EQ(frame.uid, "7700123456");
}

TEST(PhRdm6300, SkipsRubbishBeforeAFrame) {
  std::string buffer =
      "hello\xFF\x00" + frameFor({0x01, 0x02, 0x03, 0x04, 0x05});
  PhRdm6300Frame frame;
  ASSERT_TRUE(phRdm6300TakeFrame(buffer, frame));
  EXPECT_EQ(frame.uid, "0102030405");
}

TEST(PhRdm6300, RefusesAFrameWhoseChecksumIsWrong) {
  std::string buffer = frameFor({0x01, 0x02, 0x03, 0x04, 0x05});
  buffer[3] = buffer[3] == 'F' ? 'E' : 'F'; // corrupt one identity digit
  PhRdm6300Frame frame;
  EXPECT_FALSE(phRdm6300TakeFrame(buffer, frame))
      << "a bad read must not become a tag; an installation keying on the "
         "identity would act on a tag nobody presented";
}

TEST(PhRdm6300, ResynchronisesAfterAFalseStart) {
  // A stray 0x02 in the noise must not swallow the frame behind it.
  const std::string good = frameFor({0x0A, 0x0B, 0x0C, 0x0D, 0x0E});
  std::string buffer = std::string("\x02") + "not a frame at" + good;
  PhRdm6300Frame frame;
  ASSERT_TRUE(phRdm6300TakeFrame(buffer, frame));
  EXPECT_EQ(frame.uid, "0A0B0C0D0E");
}

TEST(PhRdm6300, TakesEveryFrameInABurst) {
  std::string buffer = frameFor({1, 2, 3, 4, 5}) + frameFor({6, 7, 8, 9, 10});
  PhRdm6300Frame first;
  PhRdm6300Frame second;
  ASSERT_TRUE(phRdm6300TakeFrame(buffer, first));
  ASSERT_TRUE(phRdm6300TakeFrame(buffer, second));
  EXPECT_EQ(first.uid, "0102030405");
  EXPECT_EQ(second.uid, "060708090A");
  EXPECT_TRUE(buffer.empty());
}

TEST(PhRdm6300Reader, ReportsATagAndThenItsSilence) {
  auto owned = std::make_unique<ScriptedSource>();
  ScriptedSource &source = *owned;
  PhRdm6300Reader reader(std::move(owned));

  source.chunks.push_back(frameFor({0x02, 0xDE, 0xAD, 0xBE, 0xEF}));
  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(200), tag));
  EXPECT_EQ(tag.uid, "02DEADBEEF");
  EXPECT_EQ(tag.technology, PhRfidTechnology::LowFrequency);
  EXPECT_EQ(tag.cardType, "EM4100");
  // Nothing to address: this tag is an identity and no more.
  EXPECT_EQ(tag.layout.blockCount, 0);

  // A repeat is the tag saying it is still there, so no departure yet.
  source.chunks.push_back(frameFor({0x02, 0xDE, 0xAD, 0xBE, 0xEF}));
  EXPECT_FALSE(reader.waitRemoval(std::chrono::milliseconds(100)));

  // Then the module goes quiet, which is the only way a tag can leave.
  const auto started = std::chrono::steady_clock::now();
  bool gone = false;
  while (!gone &&
         std::chrono::steady_clock::now() - started < std::chrono::seconds(3))
    gone = reader.waitRemoval(std::chrono::milliseconds(200));
  EXPECT_TRUE(gone);
}

TEST(PhRdm6300Reader, HasNoMemoryToOffer) {
  auto owned = std::make_unique<ScriptedSource>();
  ScriptedSource &source = *owned;
  PhRdm6300Reader reader(std::move(owned));
  source.chunks.push_back(frameFor({1, 2, 3, 4, 5}));
  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(200), tag));

  // The base class refuses on this backend's behalf -- there is nothing to
  // override, and a graph asking gets an honest no rather than zeroes.
  std::string data;
  EXPECT_FALSE(reader.readBlocks(0, 1, PhRfidKeyBytes{}, data));
  EXPECT_FALSE(reader.writeBlocks(0, std::string(16, 'x'), PhRfidKeyBytes{}));
}
