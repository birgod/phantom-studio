#include <device/rfid/PhRfidAccess.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/device/PhRfidReadNode.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhPort100Reader.hpp"
#include "PhRfidChipDevices.hpp"
#include "PhRfidChipProvider.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include <gtest/gtest.h>

// Unlike a PC/SC reader, a Port-100 has to be recognised and driven by this
// plugin, so what is worth testing is exactly that: whether the chip answers.
// Everything past "a card is in the field" needs a person holding one, so the
// tests stop there and say so.
namespace {

std::vector<PhPort100Device> attached() {
  return PhPort100Transport::enumerate();
}

} // namespace

TEST(PhantomRFIDTest, EnumerationNamesEachChipStably) {
  PhPort100Provider provider;
  EXPECT_EQ(provider.name(), std::string("port100"));

  const std::vector<PhRfidReaderInfo> readers = provider.listReaders();
  EXPECT_EQ(readers.size(), attached().size());
  for (const PhRfidReaderInfo &reader : readers) {
    // "054c:06c3/0876716" or "054c:06c3@3-7.4" -- what an asset stores.
    EXPECT_NE(reader.id.find(':'), std::string::npos) << reader.id;
    EXPECT_NE(reader.id.find_first_of("/@"), std::string::npos) << reader.id;
    EXPECT_FALSE(reader.name.empty());
  }
  // Asked twice, the same names: nothing in them comes from the USB address,
  // which changes every time a reader is plugged in.
  const std::vector<PhRfidReaderInfo> again = provider.listReaders();
  ASSERT_EQ(again.size(), readers.size());
  for (size_t i = 0; i < readers.size(); ++i)
    EXPECT_EQ(again[i].id, readers[i].id);
}

TEST(PhantomRFIDTest, AReaderIsNamedByItsSerialOrElseItsPort) {
  PhPort100Device device;
  device.vendorId = 0x054C;
  device.productId = 0x06C3;
  device.bus = 3;
  device.address = 17; // never part of a name
  device.port = "3-7.4";
  EXPECT_EQ(device.id(), "054c:06c3@3-7.4");

  device.serial = "0876716";
  EXPECT_EQ(device.id(), "054c:06c3/0876716");
  // Either name opens it: the serial follows the unit, the port the socket.
  EXPECT_TRUE(device.isNamedBy("054c:06c3/0876716"));
  EXPECT_TRUE(device.isNamedBy("054c:06c3@3-7.4"));
  EXPECT_FALSE(device.isNamedBy("054c:06c3@3.17"));
  EXPECT_FALSE(device.isNamedBy(""));
}

TEST(PhantomRFIDTest, UnitsSharingASerialFallBackToTheirPorts) {
  PhPort100Device a, b, c;
  a.vendorId = b.vendorId = c.vendorId = 0x054C;
  a.productId = b.productId = c.productId = 0x06C3;
  a.port = "3-7.1";
  b.port = "3-7.2";
  c.port = "3-7.3";
  a.serial = b.serial = "0000000"; // clones that all say the same thing
  c.serial = "0876716";
  std::vector<PhPort100Device> devices{a, b, c};
  phPort100DropSharedSerials(devices);
  EXPECT_EQ(devices[0].id(), "054c:06c3@3-7.1");
  EXPECT_EQ(devices[1].id(), "054c:06c3@3-7.2");
  EXPECT_EQ(devices[2].id(), "054c:06c3/0876716");
}

TEST(PhantomRFIDTest, OpeningSomethingThatIsNotThereYieldsNothing) {
  PhPort100Provider provider;
  EXPECT_EQ(provider.openReader("054c:06c3@99-99"), nullptr);
  EXPECT_EQ(provider.openReader("nonsense"), nullptr);
}

TEST(PhantomRFIDTest, TheChipAnswersInitialization) {
  const std::vector<PhPort100Device> devices = attached();
  if (devices.empty())
    GTEST_SKIP() << "no Port-100 (RC-S380) attached";

  // open() runs the soft reset, sets command type 1, reads the firmware
  // version and turns the field off. Every one of those is a round trip, so
  // this passing means the frame layer is right in both directions.
  PhPort100Reader reader(devices.front());
  ASSERT_TRUE(reader.open())
      << "the chip did not answer. A USB interface is claimed exclusively, so "
         "the usual cause is that something else already has the reader -- the "
         "editor, or another copy of this test. The log names the libusb "
         "error.";
}

TEST(PhantomRFIDTest, PollingComesBackWhenItSaidItWould) {
  const std::vector<PhPort100Device> devices = attached();
  if (devices.empty())
    GTEST_SKIP() << "no Port-100 (RC-S380) attached";

  PhPort100Reader reader(devices.front());
  ASSERT_TRUE(reader.open());

  // Whether a card happens to be lying on the reader is not this test's
  // business -- an earlier version assumed an empty field and failed on a desk
  // with a card left on it. What must hold either way is that a full poll of
  // all three technologies finishes inside the time it was given.
  PhRfidTag tag;
  const auto started = std::chrono::steady_clock::now();
  const bool found = reader.waitInsertion(std::chrono::milliseconds(300), tag);
  const auto elapsed = std::chrono::steady_clock::now() - started;
  EXPECT_LT(elapsed, std::chrono::seconds(3));

  if (found) {
    // A card was there, so rather less is left to imagination: it was sensed,
    // named and given an identity.
    EXPECT_FALSE(tag.uid.empty());
    EXPECT_FALSE(tag.cardType.empty());
    EXPECT_NE(tag.technology, PhRfidTechnology::Unknown);
  }
}

TEST(PhantomRFIDTest, TheDeviceOffersTheChipsItCanOpen) {
  PhPort100ReaderResource device;
  // One line per chip, "id\tname": what the reader dropdown lists.
  const std::string list = device.getReaderListStr();
  const size_t lines =
      list.empty() ? 0 : std::count(list.begin(), list.end(), '\n') + 1;
  EXPECT_EQ(lines, attached().size());

  // An RFID reader device like any other: a Tag sensor and RFID access.
  EXPECT_TRUE(device.find<PhTagSensor>());
  EXPECT_TRUE(device.findService<PhRfidAccess>());
}

TEST(PhantomRFIDTest, EveryReaderKindIsANewAsset) {
  for (const char *name : {"Port100ReaderResource", "Mfrc522ReaderResource",
                           "Rdm6300ReaderResource", "Pn532ReaderResource",
                           "WedgeReaderResource"}) {
    PhTypeInfo *type = PhTypeRegistry::getTypeByName(name);
    ASSERT_NE(type, nullptr) << name;
    EXPECT_EQ(type->getConstructorCount(), 1u) << name;
    EXPECT_TRUE(PhTypeChain::derivesFrom(name, "RfidReaderResource")) << name;
    EXPECT_EQ(PhTypeChain::metadataString(type, PhMeta::Category), "Device");
  }
}

TEST(PhantomRFIDTest, AReaderThatIsNotThereIsWaitedFor) {
  PhPort100ReaderResource device;
  device.setReader("054c:06c3@99.99");
  device.enable();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  // Opened, failed, and now retrying -- not streaming, and not crashed.
  EXPECT_FALSE(device.isStreaming());
  device.disable();
}
// Disabled because it needs a person: run it and hold a card on the reader.
//
//   ./bin/PhantomRFIDTest--gtest_also_run_disabled_tests \
//       --gtest_filter='*TapACard*'
//
// The same convention the render dumps use -- a probe that lives with the code
// it exercises rather than in a scratch file that rots.
TEST(PhantomRFIDTest, DISABLED_TapACardToSeeItRead) {
  const std::vector<PhPort100Device> devices = attached();
  if (devices.empty())
    GTEST_SKIP() << "no Port-100 (RC-S380) attached";

  PhPort100Reader reader(devices.front());
  ASSERT_TRUE(reader.open());

  std::printf("\n  hold a card on the reader (15s)...\n");
  std::fflush(stdout);

  PhRfidTag tag;
  ASSERT_TRUE(reader.waitInsertion(std::chrono::seconds(15), tag))
      << "nothing arrived";

  std::printf("  uid       %s\n", tag.uid.c_str());
  std::printf("  type      %s\n", tag.cardType.c_str());
  std::printf("  blocks    %d x %d bytes\n", tag.layout.blockCount,
              tag.layout.blockSize);

  if (tag.layout.blockSize == 4) {
    std::string memory;
    if (reader.readBlocks(0, 8, PhRfidKeyBytes{}, memory)) {
      std::printf("  pages 0-7 ");
      for (unsigned char byte : memory)
        std::printf("%02X", byte);
      std::printf("\n");
    } else {
      std::printf("  pages could not be read\n");
    }
  }
  std::fflush(stdout);

  std::printf("  now take it away (15s)...\n");
  std::fflush(stdout);
  EXPECT_TRUE(reader.waitRemoval(std::chrono::seconds(15)));
}

// The same path the editor drives: a real graph scene holding a real
// PhRfidReadNode, pointed at the real chip, started and then ticked.
//
//   ./bin/PhantomRFIDTest--gtest_also_run_disabled_tests \
//       --gtest_filter='*TapACardIntoAGraph*'
//
// ⚠️ A graph node only runs while its scene is playing -- onSceneStart is what
// calls start(), and onSceneUpdate is what calls process(). A stopped editor
// ticks neither, which is what "I placed a card and nothing happened" looks
// like from the outside.
TEST(PhantomRFIDTest, DISABLED_TapACardIntoAGraph) {
  const std::vector<PhPort100Device> devices = attached();
  if (devices.empty())
    GTEST_SKIP() << "no Port-100 (RC-S380) attached";

  // The asset a project would hold, on the first chip found.
  auto device = std::make_shared<PhPort100ReaderResource>();
  std::printf("\n  readers   %s\n", device->getReaderListStr().c_str());
  auto access = device->findService<PhRfidAccess>();

  PhGraphScene scene;
  auto *node =
      static_cast<PhRfidReadNode *>(scene.graph().createNode("RfidReadNode"));
  ASSERT_NE(node, nullptr) << "the node type is not registered";
  node->setDevice(std::shared_ptr<PhSensorSourceResource>(device));

  scene.start(); // what pressing play does
  std::printf("  hold a card on the reader (15s)...\n");
  std::fflush(stdout);

  // Three observations a second, because each answers a different question:
  // whether the reader thread ever saw a tag, whether the device published it,
  // and whether the node's ports carry it. Whichever one first stays empty is
  // the layer at fault.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(15);
  bool serverSawIt = false;
  std::string uid;
  int tick = 0;
  while (std::chrono::steady_clock::now() < deadline && uid.empty()) {
    scene.update(1.0 / 60.0); // what a frame does
    PhRfidTag current;
    if (access->currentTag(current)) {
      serverSawIt = true;
      std::printf("  device sees %s (%s)\n", current.uid.c_str(),
                  current.cardType.c_str());
      std::fflush(stdout);
    }
    uid = node->getOutputs()[0]->value().toString();
    if (++tick % 60 == 0) {
      std::printf(
          "  ...%ds left, device=%d node.present=%d\n",
          static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(
                               deadline - std::chrono::steady_clock::now())
                               .count()),
          static_cast<int>(serverSawIt),
          static_cast<int>(node->getOutputs()[2]->value().toBool()));
      std::fflush(stdout);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  std::printf("  --- through the graph ---\n");
  std::printf("  uid       '%s'\n", uid.c_str());
  std::printf("  cardType  '%s'\n",
              node->getOutputs()[1]->value().toString().c_str());
  std::printf("  present   %d\n",
              static_cast<int>(node->getOutputs()[2]->value().toBool()));
  std::printf(
      "  detected  %lld\n",
      static_cast<long long>(node->getOutputs()[3]->value().toInteger()));
  std::printf("  device ever saw a tag: %d\n", static_cast<int>(serverSawIt));
  std::fflush(stdout);

  scene.stop();

  // If the graph saw nothing, ask the chip directly: a card that answers here
  // but not above means the fault is between them, and one that answers
  // nowhere means it was never on the reader.
  if (uid.empty()) {
    std::printf("  --- asking the chip directly (5s) ---\n");
    std::fflush(stdout);
    PhPort100Reader direct(devices.front());
    ASSERT_TRUE(direct.open());
    PhRfidTag tag;
    const bool sawIt = direct.waitInsertion(std::chrono::seconds(5), tag);
    std::printf("  direct    %s\n", sawIt ? tag.uid.c_str() : "(nothing)");
    std::fflush(stdout);
    ADD_FAILURE() << (sawIt ? "the chip sees the card but the graph does not"
                            : "no card was on the reader at all");
    return;
  }

  EXPECT_GT(node->getOutputs()[3]->value().toInteger(), 0)
      << "no detected pulse";
}
