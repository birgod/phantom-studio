#include <PhAsyncGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhMeta.hpp>
#include <PhMockRfidProvider.hpp>
#include <PhPropertyInfo.hpp>
#include <PhRfid.hpp>
#include <PhRfidBlockNode.hpp>
#include <PhRfidNdef.hpp>
#include <PhRfidNdefNode.hpp>
#include <PhRfidReadNode.hpp>
#include <PhRfidServer.hpp>
#include <PhRfidSettings.hpp>
#include <PhSettingsServer.hpp>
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

// ── NDEF (pure codec, no reader involved) ────────────────────────────────

TEST(PhRfidNdef, TextRecordRoundTrips) {
  const PhNdefRecord record = phNdefMakeText("hello", "ja");
  EXPECT_EQ(record.kind, PhNdefKind::Text);
  EXPECT_EQ(record.type, "T");
  EXPECT_EQ(phNdefText(record), "hello");
  EXPECT_EQ(phNdefLanguage(record), "ja");
}

TEST(PhRfidNdef, UriRecordUsesTheLongestPrefix) {
  const PhNdefRecord record = phNdefMakeUri("https://www.example.com/x");
  EXPECT_EQ(record.kind, PhNdefKind::Uri);
  // "https://www." is prefix 0x02, so only the remainder is stored.
  EXPECT_EQ(static_cast<unsigned char>(record.payload[0]), 0x02);
  EXPECT_EQ(record.payload.substr(1), "example.com/x");
  EXPECT_EQ(phNdefUri(record), "https://www.example.com/x");
}

TEST(PhRfidNdef, UriWithNoKnownPrefixKeepsTheWholeString) {
  const PhNdefRecord record = phNdefMakeUri("weird://host/path");
  EXPECT_EQ(static_cast<unsigned char>(record.payload[0]), 0x00);
  EXPECT_EQ(phNdefUri(record), "weird://host/path");
}

TEST(PhRfidNdef, MessageRoundTripsThroughBytes) {
  PhNdefMessage message;
  message.records.push_back(phNdefMakeText("tag me", "en"));
  message.records.push_back(phNdefMakeUri("https://example.com"));

  PhNdefMessage parsed;
  ASSERT_TRUE(phNdefParseMessage(phNdefBuildMessage(message), parsed));
  ASSERT_EQ(parsed.records.size(), 2u);
  EXPECT_EQ(phNdefText(parsed.records[0]), "tag me");
  EXPECT_EQ(phNdefUri(parsed.records[1]), "https://example.com");
}

TEST(PhRfidNdef, LongPayloadUsesTheFourByteLength) {
  PhNdefRecord record = phNdefMakeText(std::string(400, 'x'), "en");
  PhNdefMessage message;
  message.records.push_back(record);

  const std::string bytes = phNdefBuildMessage(message);
  // Not a short record, so the header's SR bit is clear.
  EXPECT_EQ(static_cast<unsigned char>(bytes[0]) & 0x10, 0);

  PhNdefMessage parsed;
  ASSERT_TRUE(phNdefParseMessage(bytes, parsed));
  ASSERT_EQ(parsed.records.size(), 1u);
  EXPECT_EQ(phNdefText(parsed.records[0]).size(), 400u);
}

TEST(PhRfidNdef, Type2NeedsTheCapabilityContainer) {
  PhNdefMessage message;
  message.records.push_back(phNdefMakeText("hi", "en"));

  std::string memory(64, '\0');
  const std::string tlv = phNdefBuildType2(message);
  memory.replace(phNdefType2UserOffset, tlv.size(), tlv);

  // Without the magic byte in page 3 the tag was never formatted for NDEF, and
  // whatever sits in the user area is not a message.
  PhNdefMessage parsed;
  EXPECT_FALSE(phNdefParseType2(memory, parsed));

  memory[12] = static_cast<char>(phNdefType2Magic);
  ASSERT_TRUE(phNdefParseType2(memory, parsed));
  ASSERT_EQ(parsed.records.size(), 1u);
  EXPECT_EQ(phNdefText(parsed.records[0]), "hi");
}

TEST(PhRfidNdef, Type2SkipsOtherTlvBlocks) {
  PhNdefMessage message;
  message.records.push_back(phNdefMakeUri("tel:12345"));

  std::string memory(80, '\0');
  memory[12] = static_cast<char>(phNdefType2Magic);
  std::string area;
  area.push_back(static_cast<char>(0x01)); // lock control TLV
  area.push_back(static_cast<char>(0x03)); // ... three bytes long
  area.append(3, '\x11');
  area += phNdefBuildType2(message);
  memory.replace(phNdefType2UserOffset, area.size(), area);

  PhNdefMessage parsed;
  ASSERT_TRUE(phNdefParseType2(memory, parsed));
  ASSERT_EQ(parsed.records.size(), 1u);
  EXPECT_EQ(phNdefUri(parsed.records[0]), "tel:12345");
}

// ── Keys ─────────────────────────────────────────────────────────────────

TEST(PhRfidKeys, NamesResolveToBytesFromTheSettings) {
  PhSettingsServer settings;
  ASSERT_TRUE(settings.initialize());
  PhRfidSettings *section = PhSettingsServer::section<PhRfidSettings>();
  ASSERT_NE(section, nullptr);
  section->keys["door"] = "A0A1A2A3A4A5";
  section->keys["bad"] = "not hex";

  PhRfidServer server;
  ASSERT_TRUE(server.initialize());

  const PhRfidKeyBytes resolved =
      server.resolveKey({PhRfidKeyKind::MifareB, "door"});
  EXPECT_EQ(resolved.kind, PhRfidKeyKind::MifareB); // the kind is the node's
  EXPECT_EQ(resolved.bytes, std::string("\xA0\xA1\xA2\xA3\xA4\xA5", 6));

  // No name is the factory default, which is not a secret and not stored.
  EXPECT_TRUE(server.resolveKey({PhRfidKeyKind::MifareA, ""}).bytes.empty());
  // A name nobody set on this machine, and a value that is not hex, both fall
  // back rather than passing junk to the card.
  EXPECT_TRUE(
      server.resolveKey({PhRfidKeyKind::MifareA, "nosuch"}).bytes.empty());
  EXPECT_TRUE(server.resolveKey({PhRfidKeyKind::MifareA, "bad"}).bytes.empty());

  section->keys.clear();
  server.finalize();
  settings.finalize();
}

TEST(PhRfidKeys, TheSectionIsUserScopedAndSecret) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("RfidSettings");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(PhSettingsServer::scopeOf(type), PhSettingsScope::User);
  EXPECT_EQ(PhSettingsServer::domainOf(type), PhSettingsDomain::Runtime);
  PhPropertyInfo *keys = type->getProperty("keys");
  ASSERT_NE(keys, nullptr);
  EXPECT_TRUE(keys->metaBool(PhMeta::Secret));
}

// ── Memory nodes ─────────────────────────────────────────────────────────

namespace {

// Drive an async node to completion the way the graph would: one tick to see
// the trigger and launch, then ticks until the job lands.
void runAsync(PhAsyncGraphNode &node) {
  ASSERT_TRUE(waitFor([&] {
    node.process();
    return !node.running();
  }));
  node.process(); // publishResult
}

PhRfidTag makeNtag() {
  PhRfidTag tag;
  tag.uid = "04NTAG";
  tag.technology = PhRfidTechnology::Iso14443A;
  tag.cardType = "NTAG215";
  tag.layout = {.blockCount = 32, .blockSize = 4, .blocksPerSector = 0};
  return tag;
}

} // namespace

TEST(PhRfidBlockNode, ReadsAndWritesThroughTheReaderThread) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  std::string memory(64, '\0');
  memory.replace(16, 5, "HELLO");
  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0406"), memory);

  PhRfidBlockReadNode read;
  read.setRfidServer(&server);
  read.setReader(kReaderA);
  read.start();

  auto ins = read.getInputs();
  ASSERT_EQ(ins.size(), 3u);
  read.process(); // baseline: the initial trigger value is not an edge
  ins[1]->setValue(PhVariant(1)); // block
  ins[2]->setValue(PhVariant(1)); // count
  ins[0]->setValue(PhVariant(1)); // pulse "read"
  runAsync(read);

  auto outs = read.getOutputs();
  ASSERT_EQ(outs.size(), 3u);
  EXPECT_EQ(outs[0]->value().toString().substr(0, 5), "HELLO");
  EXPECT_GT(outs[1]->value().toInteger(), 0); // done
  EXPECT_EQ(outs[2]->value().toInteger(), 0); // failed
  read.stop();

  PhRfidBlockWriteNode write;
  write.setRfidServer(&server);
  write.setReader(kReaderA);
  write.start();

  auto wins = write.getInputs();
  ASSERT_EQ(wins.size(), 3u);
  write.process();
  wins[1]->setValue(PhVariant(2));
  wins[2]->setValue(PhVariant(std::string(16, 'W')));
  wins[0]->setValue(PhVariant(1));
  runAsync(write);

  auto wouts = write.getOutputs();
  EXPECT_GT(wouts[0]->value().toInteger(), 0); // done
  EXPECT_EQ(mock.memory(PhMockRfidProvider::kReaderA).substr(32, 16),
            std::string(16, 'W'));
  write.stop();

  server.finalize();
}

TEST(PhRfidBlockNode, FailsWithNoTagRatherThanHanging) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  installMock(server);

  PhRfidBlockReadNode read;
  read.setRfidServer(&server);
  read.setReader(kReaderA);
  read.start();

  auto ins = read.getInputs();
  read.process();
  ins[0]->setValue(PhVariant(1));
  runAsync(read);

  auto outs = read.getOutputs();
  EXPECT_EQ(outs[1]->value().toInteger(), 0); // done never fired
  EXPECT_GT(outs[2]->value().toInteger(), 0); // failed did

  read.stop();
  server.finalize();
}

TEST(PhRfidNdefNode, WritesAMessageAnotherNodeThenReads) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  // A blank NTAG that has been formatted for NDEF.
  std::string memory(128, '\0');
  memory[12] = static_cast<char>(phNdefType2Magic);
  mock.presentTag(PhMockRfidProvider::kReaderA, makeNtag(), memory);

  PhRfidNdefWriteNode write;
  write.setRfidServer(&server);
  write.setReader(kReaderA);
  write.start();

  // The node reads the tag's layout from the field, so the card has to be there
  // before the trigger -- which is what wiring "write" to "detected" gives you.
  PhRfidTag present;
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, present); }));

  auto wins = write.getInputs();
  ASSERT_EQ(wins.size(), 3u);
  write.process();
  wins[1]->setValue(PhVariant(std::string("scan me")));
  wins[2]->setValue(PhVariant(std::string("https://example.com/a")));
  wins[0]->setValue(PhVariant(1));
  runAsync(write);
  EXPECT_GT(write.getOutputs()[0]->value().toInteger(), 0); // done
  write.stop();

  PhRfidNdefReadNode read;
  read.setRfidServer(&server);
  read.setReader(kReaderA);
  read.start();
  // The write node's claim was the last one, so the reader closed and reopened
  // here: this node's view of the field starts empty again.
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, present); }));

  auto rins = read.getInputs();
  read.process();
  rins[0]->setValue(PhVariant(1));
  runAsync(read);

  auto outs = read.getOutputs();
  ASSERT_EQ(outs.size(), 5u);
  EXPECT_EQ(outs[0]->value().toString(), "scan me");
  EXPECT_EQ(outs[1]->value().toString(), "https://example.com/a");
  EXPECT_EQ(outs[2]->value().toInteger(), 2);
  EXPECT_GT(outs[3]->value().toInteger(), 0); // done
  read.stop();

  server.finalize();
}

TEST(PhRfidNdefNode, RefusesACardItCannotAddressAsPages) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());
  PhMockRfidProvider &mock = installMock(server);

  // Mifare Classic: 16-byte blocks and a MAD sector, which is not decoded.
  mock.presentTag(PhMockRfidProvider::kReaderA, makeTag("0407"),
                  std::string(64, '\0'));

  PhRfidNdefReadNode read;
  read.setRfidServer(&server);
  read.setReader(kReaderA);
  read.start();
  PhRfidTag present;
  ASSERT_TRUE(waitFor([&] { return server.currentTag(kReaderA, present); }));

  auto ins = read.getInputs();
  read.process();
  ins[0]->setValue(PhVariant(1));
  read.process();
  EXPECT_FALSE(read.running());                            // never launched
  EXPECT_EQ(read.getOutputs()[3]->value().toInteger(), 0); // done
  // The trigger was consumed, so it is answered rather than swallowed.
  EXPECT_GT(read.getOutputs()[4]->value().toInteger(), 0); // failed

  read.stop();
  server.finalize();
}

TEST(PhRfidAccessNode, MemoryNodesInheritTheReaderAndKeyProperties) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("RfidBlockReadNode");
  ASSERT_NE(type, nullptr);

  // Declared once on PhRfidAccessNode, so the lookup has to walk the bases --
  // which is what the property panel does when it draws one of these.
  PhRfidBlockReadNode node;
  void *adjusted = nullptr;
  PhPropertyInfo *reader = type->findProperty("reader", &node, &adjusted);
  ASSERT_NE(reader, nullptr);
  EXPECT_EQ(reader->getMetadata("widget").toString(), "rfidReader");

  PhPropertyInfo *keyName = type->findProperty("keyName", &node, &adjusted);
  EXPECT_NE(keyName, nullptr);
  PhPropertyInfo *keyKind = type->findProperty("keyKind", &node, &adjusted);
  ASSERT_NE(keyKind, nullptr);
  EXPECT_EQ(keyKind->getMetadata("enum").toString(), "RfidKeyKind");

  // The base is not a node kind: it must not show up in the creation menu.
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("RfidAccessNode");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->getConstructorCount(), 0u);
}
