#include <PhGraphPort.hpp>
#include <PhMockRfidProvider.hpp>
#include <PhPropertyInfo.hpp>
#include <PhRfid.hpp>
#include <PhRfidReadNode.hpp>
#include <PhRfidServer.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhVariant.hpp>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

const std::string kReaderA =
    PhMockRfidProvider::qualifiedId(PhMockRfidProvider::kReaderA);
const std::string kReaderB =
    PhMockRfidProvider::qualifiedId(PhMockRfidProvider::kReaderB);

// The reader runs on its own thread, so every observation here is eventual.
template <typename Predicate> bool waitFor(Predicate predicate) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

PhRfidTag makeTag(const std::string &uid) {
  PhRfidTag tag;
  tag.uid = uid;
  tag.technology = PhRfidTechnology::Iso14443A;
  tag.cardType = "Mifare1K";
  tag.layout = {.blockCount = 4, .blockSize = 16, .blocksPerSector = 4};
  return tag;
}

// The mock provider PhRfidServer registers for itself, so a test can inject
// tags into the very readers the server is polling.
PhMockRfidProvider &installMock(PhRfidServer &server) {
  auto provider = std::make_shared<PhMockRfidProvider>();
  PhMockRfidProvider &mock = *provider;
  server.registerProvider(provider); // replaces the built-in one by name
  return mock;
}

} // namespace

TEST(PhRfidServer, RegistersMockProviderAndListsQualifiedReaders) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_TRUE(server.hasProvider(PhMockRfidProvider::kName));

  const auto readers = server.listReaders();
  ASSERT_EQ(readers.size(), 2u);
  EXPECT_EQ(readers[0].id, kReaderA);
  EXPECT_EQ(readers[0].provider, PhMockRfidProvider::kName);
  EXPECT_FALSE(readers[0].name.empty());

  server.finalize();
}

TEST(PhRfidServer, UnknownReaderIdOpensNothing) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());

  EXPECT_EQ(server.subscribe("nosuch:reader"), 0u);
  EXPECT_EQ(server.subscribe("unqualified"), 0u); // no provider prefix

  server.finalize();
}

TEST(PhRfidServer, DeliversArrivalAndRemoval) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  std::atomic<int> arrivals{0};
  std::atomic<int> departures{0};
  std::string seen;
  std::mutex seenMutex;

  const auto subscription =
      server.subscribe(kReaderA, [&](const PhRfidTag &tag, bool present) {
        if (present) {
          std::lock_guard<std::mutex> lock(seenMutex);
          seen = tag.uid;
          ++arrivals;
        } else {
          ++departures;
        }
      });
  ASSERT_NE(subscription, 0u);

  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("04A1B2C3"));
  ASSERT_TRUE(waitFor([&] { return arrivals.load() == 1; }));
  {
    std::lock_guard<std::mutex> lock(seenMutex);
    EXPECT_EQ(seen, "04A1B2C3");
  }

  PhRfidTag current;
  ASSERT_TRUE(server.currentTag(kReaderA, current));
  EXPECT_EQ(current.cardType, "Mifare1K");

  mock.removeTag(PhMockRfidProvider::kReaderA);
  ASSERT_TRUE(waitFor([&] { return departures.load() == 1; }));
  EXPECT_FALSE(server.currentTag(kReaderA, current));

  server.unsubscribe(subscription);
  server.finalize();
}

TEST(PhRfidServer, ReadersAreIndependent) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  std::atomic<int> onA{0};
  std::atomic<int> onB{0};
  const auto a =
      server.subscribe(kReaderA, [&](const PhRfidTag &, bool present) {
        onA += present ? 1 : 0;
      });
  const auto b =
      server.subscribe(kReaderB, [&](const PhRfidTag &, bool present) {
        onB += present ? 1 : 0;
      });
  ASSERT_NE(a, 0u);
  ASSERT_NE(b, 0u);

  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0401"));
  ASSERT_TRUE(waitFor([&] { return onA.load() == 1; }));
  EXPECT_EQ(onB.load(), 0);

  server.unsubscribe(a);
  server.unsubscribe(b);
  server.finalize();
}

TEST(PhRfidServer, OneReaderIsSharedByEverySubscriber) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  std::atomic<int> first{0};
  std::atomic<int> second{0};
  const auto a = server.subscribe(
      kReaderA, [&](const PhRfidTag &, bool present) { first += present; });
  const auto b = server.subscribe(
      kReaderA, [&](const PhRfidTag &, bool present) { second += present; });
  ASSERT_NE(a, 0u);
  ASSERT_NE(b, 0u);

  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0402"));
  ASSERT_TRUE(waitFor([&] { return first.load() == 1 && second.load() == 1; }));

  // The reader stays open while one claim remains, and closes with the last.
  server.unsubscribe(a);
  PhRfidTag tag;
  EXPECT_TRUE(server.currentTag(kReaderA, tag));
  server.unsubscribe(b);
  EXPECT_FALSE(server.currentTag(kReaderA, tag));

  server.finalize();
}

TEST(PhRfidServer, HoldWithoutCallbackKeepsTheReaderOpen) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  const auto hold = server.subscribe(kReaderA); // no callback: a plain claim
  ASSERT_NE(hold, 0u);

  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0403"));
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, tag); }));
  EXPECT_EQ(tag.uid, "0403");

  server.unsubscribe(hold);
  server.finalize();
}

TEST(PhRfidServer, RunOnReaderReachesTheHandle) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  // Not open yet: nothing to run on.
  EXPECT_FALSE(server.runOnReader(kReaderA, [](PhRfidReader &) {}));

  const auto hold = server.subscribe(kReaderA);
  ASSERT_NE(hold, 0u);

  std::string memory(64, '\0');
  memory.replace(16, 4, "DATA");
  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0404"), memory);
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, tag); }));

  PhRfidKeyBytes key{PhRfidKeyKind::MifareA, "SECRET"};
  std::string block;
  bool ok = false;
  ASSERT_TRUE(server.runOnReader(kReaderA, [&](PhRfidReader &reader) {
    ok = reader.readBlocks(1, 1, key, block);
  }));
  EXPECT_TRUE(ok);
  ASSERT_EQ(block.size(), 16u);
  EXPECT_EQ(block.substr(0, 4), "DATA");
  // The resolved bytes reach the provider, not the name they were stored under.
  EXPECT_EQ(mock.lastKey(PhMockRfidProvider::kReaderA).bytes, "SECRET");

  ASSERT_TRUE(server.runOnReader(kReaderA, [&](PhRfidReader &reader) {
    ok = reader.writeBlocks(2, std::string(16, 'Z'), key);
  }));
  EXPECT_TRUE(ok);
  EXPECT_EQ(mock.memory(PhMockRfidProvider::kReaderA).substr(32, 16),
            std::string(16, 'Z'));

  server.unsubscribe(hold);
  server.finalize();
}

TEST(PhRfidServer, UnregisterProviderClosesItsReaders) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  const auto hold = server.subscribe(kReaderA);
  ASSERT_NE(hold, 0u);
  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0405"));
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, tag); }));

  // What a plugin does from finalize(), right before it is unmapped: nothing of
  // its may still be running when this returns.
  server.unregisterProvider(PhMockRfidProvider::kName);

  EXPECT_FALSE(server.hasProvider(PhMockRfidProvider::kName));
  EXPECT_FALSE(server.currentTag(kReaderA, tag));
  EXPECT_FALSE(server.runOnReader(kReaderA, [](PhRfidReader &) {}));
  EXPECT_TRUE(server.listReaders().empty());

  server.finalize();
}

TEST(PhRfidReadNode, ReportsTheTagAndFiresBothEdges) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  PhRfidReadNode node;
  node.setRfidServer(&server);
  node.setReader(kReaderA);
  node.start();

  auto outs = node.getOutputs();
  ASSERT_EQ(outs.size(), 5u);
  const int64_t detected0 = outs[3]->value().toInteger();
  const int64_t removed0 = outs[4]->value().toInteger();

  node.process();
  EXPECT_FALSE(outs[2]->value().toBool());

  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("04FEEDFACE"));
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, tag); }));

  node.process();
  EXPECT_EQ(outs[0]->value().toString(), "04FEEDFACE");
  EXPECT_EQ(outs[1]->value().toString(), "Mifare1K");
  EXPECT_TRUE(outs[2]->value().toBool());
  EXPECT_EQ(outs[3]->value().toInteger(), detected0 + 1);
  EXPECT_EQ(outs[4]->value().toInteger(), removed0);

  // Nothing changed: the exec pin must not fire again.
  node.process();
  EXPECT_EQ(outs[3]->value().toInteger(), detected0 + 1);

  mock.removeTag(PhMockRfidProvider::kReaderA);
  ASSERT_TRUE(waitFor([&] { return !server.currentTag(kReaderA, tag); }));

  node.process();
  EXPECT_FALSE(outs[2]->value().toBool());
  // The identity survives the departure, so a graph can act on it.
  EXPECT_EQ(outs[0]->value().toString(), "04FEEDFACE");
  EXPECT_GT(outs[4]->value().toInteger(), removed0);

  node.stop();
  server.finalize();
}

TEST(PhRfidReadNode, ReaderPropertyUsesTheRfidReaderWidget) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("RfidReadNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("reader");
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->getMetadata("widget").toString(), "rfidReader");
}

TEST(PhRfidHex, RoundTripsThroughTheOneSpelling) {
  const std::string bytes("\x04\xa1\xff\x00", 4);
  EXPECT_EQ(phRfidToHex(bytes), "04A1FF00");

  std::string decoded;
  ASSERT_TRUE(phRfidFromHex("04a1FF00", decoded));
  EXPECT_EQ(decoded, bytes);

  EXPECT_FALSE(phRfidFromHex("ABC", decoded)); // odd length
  EXPECT_FALSE(phRfidFromHex("ZZ", decoded));  // not hex
}
