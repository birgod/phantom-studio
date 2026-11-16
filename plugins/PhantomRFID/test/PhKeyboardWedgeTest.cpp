#include "PhKeyboardWedge.hpp"

#include <chrono>
#include <deque>
#include <string>

#include <gtest/gtest.h>

// A keyboard wedge has no protocol to get wrong, so what is left is the
// decoding -- and the name match, which is the only thing standing between
// this plugin and somebody's keyboard.
namespace {

class ScriptedKeys : public PhWedgeSource {
public:
  std::deque<std::string> chunks;

  bool drain(std::string &into) override {
    if (!chunks.empty()) {
      into += chunks.front();
      chunks.pop_front();
    }
    return true;
  }
};

std::string typeOut(const std::string &text) { return text + "\n"; }

} // namespace

TEST(PhWedge, AssemblesALineIntoAnIdentity) {
  std::string buffer;
  std::string identity;
  for (char key : std::string("0008675309"))
    EXPECT_FALSE(phWedgeTakeIdentity(buffer, key, identity));
  ASSERT_TRUE(phWedgeTakeIdentity(buffer, '\n', identity));
  EXPECT_EQ(identity, "0008675309");
  EXPECT_TRUE(buffer.empty()) << "the line was not consumed";
}

TEST(PhWedge, IgnoresWhateverIsNotPartOfTheNumber) {
  std::string buffer;
  std::string identity;
  // These readers can be configured with a prefix or a trailing tab, and some
  // send hex. Letters that are hex digits are kept; punctuation is not.
  for (char key : std::string("-04:A1-b2"))
    phWedgeTakeIdentity(buffer, key, identity);
  ASSERT_TRUE(phWedgeTakeIdentity(buffer, '\n', identity));
  EXPECT_EQ(identity, "04A1B2") << "case is normalised, punctuation dropped";
}

TEST(PhWedge, AStrayEnterIsNotACard) {
  std::string buffer;
  std::string identity;
  EXPECT_FALSE(phWedgeTakeIdentity(buffer, '\n', identity));
}

// The safety argument for the whole provider: a device is only taken over if
// its name says it is a reader.
TEST(PhWedge, TellsAReaderFromAKeyboard) {
  EXPECT_TRUE(phWedgeNameLooksLikeAReader(
      "Sycreader RFID Technology Co., Ltd SYC ID&IC USB Reader"));
  EXPECT_TRUE(phWedgeNameLooksLikeAReader("Generic RFID Card Reader"));

  // Everything a person actually types on must be left alone.
  EXPECT_FALSE(phWedgeNameLooksLikeAReader("AT Translated Set 2 keyboard"));
  EXPECT_FALSE(phWedgeNameLooksLikeAReader("Logitech USB Receiver"));
  EXPECT_FALSE(phWedgeNameLooksLikeAReader("Apple Inc. Magic Keyboard"));
  EXPECT_FALSE(phWedgeNameLooksLikeAReader("HDA Intel PCH Headphone Mic"));
}

TEST(PhWedgeReader, ReportsATapAndThenTheSilenceAfterIt) {
  auto owned = std::make_unique<ScriptedKeys>();
  ScriptedKeys &keys = *owned;
  PhWedgeReader reader(std::move(owned));

  keys.chunks.push_back(typeOut("0008675309"));
  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(200), tag));
  EXPECT_EQ(tag.uid, "0008675309");
  // The reader cannot say what the card was, and says so rather than
  // guessing from the number's shape.
  EXPECT_EQ(tag.cardType, "Unknown");
  EXPECT_EQ(tag.technology, PhRfidTechnology::Unknown);
  // Nothing is addressable: the reader hands over a number and no more.
  EXPECT_EQ(tag.layout.blockCount, 0);
  std::string data;
  EXPECT_FALSE(reader.readBlocks(0, 1, PhRfidKeyBytes{}, data));

  // ⚠️ Most of these report a tap rather than a presence, so the card is
  // reported gone once the typing stops -- while it may well still be lying on
  // the reader. Nothing in the stream can tell the difference.
  const auto started = std::chrono::steady_clock::now();
  bool gone = false;
  while (!gone &&
         std::chrono::steady_clock::now() - started < std::chrono::seconds(3))
    gone = reader.waitRemoval(std::chrono::milliseconds(200));
  EXPECT_TRUE(gone);
}

TEST(PhWedgeReader, ARepeatingReaderKeepsTheCardPresent) {
  auto owned = std::make_unique<ScriptedKeys>();
  ScriptedKeys &keys = *owned;
  PhWedgeReader reader(std::move(owned));

  keys.chunks.push_back(typeOut("1234567890"));
  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::milliseconds(200), tag));

  // A reader that types the same number again is saying the card is still
  // there, and that must not read as a departure.
  keys.chunks.push_back(typeOut("1234567890"));
  EXPECT_FALSE(reader.waitRemoval(std::chrono::milliseconds(100)));
}
