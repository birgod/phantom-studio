#include <device/rfid/PhRfid.hpp>
#include <device/rfid/PhRfidAccess.hpp>
#include <device/rfid/PhRfidNdef.hpp>
#include <device/rfid/PhRfidReader.hpp>
#include <device/rfid/PhRfidSettings.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/device/PhRfidReaderResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/graph/PhAsyncGraphNode.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/device/PhRfidBlockNode.hpp>
#include <scene/graph/nodes/device/PhRfidNdefNode.hpp>
#include <scene/graph/nodes/device/PhRfidReadNode.hpp>
#include <settings/PhSettingsServer.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

// The reader runs on its own thread, so every observation here is eventual.
template <typename Predicate> bool waitFor(Predicate predicate) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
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

// One simulated reader's field, shared by the handles opened onto it.
struct MockField {
  std::mutex mutex;
  std::condition_variable changed;
  bool present = false;
  PhRfidTag tag;
  std::string memory;
  PhRfidKeyBytes lastKey;
};

// What a plugin writes for a kind of reader: the handle. `_reported` is this
// handle's view of the field, so waitInsertion answers an arrival it has not
// reported yet.
class MockReader : public PhRfidReader {
public:
  explicit MockReader(std::shared_ptr<MockField> field)
      : _field(std::move(field)) {}

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override {
    std::unique_lock<std::mutex> lock(_field->mutex);
    if (!_field->changed.wait_for(
            lock, timeout, [&] { return _field->present && !_reported; }))
      return false;
    _reported = true;
    tag = _field->tag;
    return true;
  }

  bool waitRemoval(std::chrono::milliseconds timeout) override {
    std::unique_lock<std::mutex> lock(_field->mutex);
    if (!_field->changed.wait_for(
            lock, timeout, [&] { return !_field->present && _reported; }))
      return false;
    _reported = false;
    return true;
  }

  bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                  std::string &out) override {
    std::lock_guard<std::mutex> lock(_field->mutex);
    size_t offset, length;
    if (!span(block, count, offset, length))
      return false;
    _field->lastKey = key;
    out = _field->memory.substr(offset, length);
    return true;
  }

  bool writeBlocks(int block, const std::string &data,
                   const PhRfidKeyBytes &key) override {
    std::lock_guard<std::mutex> lock(_field->mutex);
    const int blockSize = _field->tag.layout.blockSize;
    if (blockSize <= 0 || data.size() % static_cast<size_t>(blockSize) != 0)
      return false;
    size_t offset, length;
    if (!span(block, static_cast<int>(data.size()) / blockSize, offset, length))
      return false;
    _field->lastKey = key;
    _field->memory.replace(offset, length, data);
    return true;
  }

private:
  bool span(int block, int count, size_t &offset, size_t &length) const {
    const PhRfidBlockLayout &layout = _field->tag.layout;
    if (!_field->present || block < 0 || count <= 0 || layout.blockSize <= 0 ||
        block + count > layout.blockCount)
      return false;
    offset = static_cast<size_t>(block) * layout.blockSize;
    length = static_cast<size_t>(count) * layout.blockSize;
    return offset + length <= _field->memory.size();
  }

  std::shared_ptr<MockField> _field;
  bool _reported = false;
};

// What a plugin writes for a kind of reader: the device asset, which only
// says how to open one. Everything else is PhRfidReaderResource's.
class MockReaderDevice : public PhRfidReaderResource {
public:
  std::shared_ptr<MockField> field = std::make_shared<MockField>();
  std::atomic<int> opens{0};
  std::atomic<bool> openFails{false};

  ~MockReaderDevice() override { stopDriver(); }

  void presentTag(const PhRfidTag &tag, const std::string &memory = {}) {
    {
      std::lock_guard<std::mutex> lock(field->mutex);
      field->present = true;
      field->tag = tag;
      field->memory = memory;
    }
    field->changed.notify_all();
  }

  void removeTag() {
    {
      std::lock_guard<std::mutex> lock(field->mutex);
      field->present = false;
    }
    field->changed.notify_all();
  }

  std::string memory() {
    std::lock_guard<std::mutex> lock(field->mutex);
    return field->memory;
  }

  PhRfidKeyBytes lastKey() {
    std::lock_guard<std::mutex> lock(field->mutex);
    return field->lastKey;
  }

  // What a property setter does when the reader it names changes.
  void retarget() { restartDriver(); }

protected:
  std::unique_ptr<PhRfidReader> openReader() override {
    ++opens;
    if (openFails)
      return nullptr;
    return std::make_unique<MockReader>(field);
  }
};

std::shared_ptr<PhSensorSourceResource>
asDevice(const std::shared_ptr<MockReaderDevice> &device) {
  return device;
}

bool currentTag(PhSensorSourceResource &device, PhRfidTag &tag) {
  auto access = device.findService<PhRfidAccess>();
  return access && access->currentTag(tag);
}

} // namespace

// ── Reader device ────────────────────────────────────────────────────────

TEST(PhRfidReaderResource, OffersATagSensorAndAccess) {
  MockReaderDevice device;
  EXPECT_TRUE(device.find<PhTagSensor>("Tag"));
  EXPECT_TRUE(device.findService<PhRfidAccess>("Access"));
  EXPECT_EQ(device.getServiceNames(),
            std::vector<std::string>{"rfidAccess/Access"});

  // The base is no device of its own: a plugin's reader type is.
  PhTypeInfo *base = PhTypeRegistry::getTypeByName("RfidReaderResource");
  ASSERT_NE(base, nullptr);
  EXPECT_EQ(base->getConstructorCount(), 0u);
}

TEST(PhRfidReaderResource, PublishesEveryArrivalAndRemoval) {
  MockReaderDevice device;
  device.enable();
  ASSERT_TRUE(waitFor([&] { return device.isStreaming(); }));
  auto tags = device.find<PhTagSensor>();

  device.presentTag(makeTag("04A1B2C3"));
  ASSERT_TRUE(waitFor([&] { return tags->frameCount() == 1; }));
  EXPECT_TRUE(tags->latest()->present);
  EXPECT_EQ(tags->latest()->tag.uid, "04A1B2C3");
  PhRfidTag current;
  ASSERT_TRUE(currentTag(device, current));
  EXPECT_EQ(current.cardType, "Mifare1K");

  device.removeTag();
  ASSERT_TRUE(waitFor([&] { return tags->frameCount() == 2; }));
  EXPECT_FALSE(tags->latest()->present);
  // The departure carries the tag that left.
  EXPECT_EQ(tags->latest()->tag.uid, "04A1B2C3");
  EXPECT_FALSE(currentTag(device, current));

  device.disable();
  EXPECT_FALSE(device.isStreaming());
}

TEST(PhRfidReaderResource, ReadersAreIndependent) {
  MockReaderDevice a, b;
  a.enable();
  b.enable();
  a.presentTag(makeTag("0401"));
  ASSERT_TRUE(
      waitFor([&] { return a.find<PhTagSensor>()->frameCount() == 1; }));
  EXPECT_EQ(b.find<PhTagSensor>()->frameCount(), 0u);
  a.disable();
  b.disable();
}

TEST(PhRfidReaderResource, OneReaderServesEveryUser) {
  MockReaderDevice device;
  device.enable();
  device.enable();
  device.presentTag(makeTag("0402"));
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return currentTag(device, tag); }));
  EXPECT_EQ(device.opens.load(), 1);

  // Open while one user remains, closed with the last -- and a tag still in
  // the field is reported gone, since nobody is watching it any more.
  device.disable();
  EXPECT_TRUE(currentTag(device, tag));
  device.disable();
  EXPECT_FALSE(currentTag(device, tag));
  EXPECT_FALSE(device.find<PhTagSensor>()->latest()->present);
}

TEST(PhRfidReaderResource, AccessRunsOnTheReaderThread) {
  MockReaderDevice device;
  auto access = device.findService<PhRfidAccess>();
  // Not open: nothing to run on.
  EXPECT_FALSE(access->run([](PhRfidReader &) {}));

  device.enable();
  std::string memory(64, '\0');
  memory.replace(16, 4, "DATA");
  device.presentTag(makeTag("0404"), memory);
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return access->currentTag(tag); }));

  PhRfidKeyBytes key{PhRfidKeyKind::MifareA, "SECRET"};
  std::string block;
  bool ok = false;
  std::thread::id ranOn;
  ASSERT_TRUE(access->run([&](PhRfidReader &reader) {
    ranOn = std::this_thread::get_id();
    ok = reader.readBlocks(1, 1, key, block);
  }));
  EXPECT_NE(ranOn, std::this_thread::get_id());
  EXPECT_TRUE(ok);
  ASSERT_EQ(block.size(), 16u);
  EXPECT_EQ(block.substr(0, 4), "DATA");
  // The resolved bytes reach the reader, not the name they were stored under.
  EXPECT_EQ(device.lastKey().bytes, "SECRET");

  ASSERT_TRUE(access->run([&](PhRfidReader &reader) {
    ok = reader.writeBlocks(2, std::string(16, 'Z'), key);
  }));
  EXPECT_TRUE(ok);
  EXPECT_EQ(device.memory().substr(32, 16), std::string(16, 'Z'));

  device.disable();
  EXPECT_FALSE(access->run([](PhRfidReader &) {}));
}

TEST(PhRfidReaderResource, KeepsTryingAReaderThatWouldNotOpen) {
  MockReaderDevice device;
  device.openFails = true;
  device.enable();
  ASSERT_TRUE(waitFor([&] { return device.opens.load() >= 1; }));
  EXPECT_FALSE(device.isStreaming());

  device.openFails = false;
  EXPECT_TRUE(waitFor([&] { return device.isStreaming(); }));
  device.disable();
}

// Reported: an RC-S300 that saw a card it could not identify threw on every
// poll, and the loop went straight round again -- 744 polls and log lines in a
// quarter of a second. A poll that comes back early with nothing still takes
// its time, and a request is not held up by that wait.
TEST(PhRfidReaderResource, AReaderThatFailsAtOnceDoesNotSpin) {
  struct FailingReader : PhRfidReader {
    std::atomic<int> *polls;
    explicit FailingReader(std::atomic<int> *p) : polls(p) {}
    bool waitInsertion(std::chrono::milliseconds, PhRfidTag &) override {
      ++*polls;
      return false; // at once, as a thrown exception would
    }
    bool waitRemoval(std::chrono::milliseconds) override {
      ++*polls;
      return false;
    }
  };
  struct FailingDevice : PhRfidReaderResource {
    std::atomic<int> polls{0};
    ~FailingDevice() override { stopDriver(); }
    std::unique_ptr<PhRfidReader> openReader() override {
      return std::make_unique<FailingReader>(&polls);
    }
  };

  FailingDevice device;
  device.enable();
  ASSERT_TRUE(waitFor([&] { return device.polls.load() >= 1; }));
  const int before = device.polls.load();
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const int polled = device.polls.load() - before;
  EXPECT_LE(polled, 8) << "the loop spun";
  // Still polling, at whatever pace the machine keeps: a count in the window
  // fails on a hosted macOS runner, whose waits end so late there that two
  // polls fit in half a second, run alone.
  const int after = device.polls.load();
  EXPECT_TRUE(waitFor([&] { return device.polls.load() >= after + 2; }))
      << "the loop stopped polling";

  const auto start = std::chrono::steady_clock::now();
  EXPECT_TRUE(device.findService<PhRfidAccess>()->run([](PhRfidReader &) {}));
  EXPECT_LT(std::chrono::steady_clock::now() - start,
            std::chrono::milliseconds(80))
      << "a request waited out the poll";
  device.disable();
}

TEST(PhRfidReaderResource, ReopensWhenItsSettingsChange) {
  MockReaderDevice device;
  device.enable();
  ASSERT_TRUE(waitFor([&] { return device.isStreaming(); }));
  device.retarget();
  EXPECT_TRUE(waitFor([&] { return device.opens.load() == 2; }));
  EXPECT_TRUE(waitFor([&] { return device.isStreaming(); }));
  device.disable();
}

TEST(PhRfidReaderResource, TheEngineStopsTheReadersOfAPlugin) {
  MockReaderDevice reader;
  reader.enable();
  ASSERT_TRUE(waitFor([&] { return reader.isStreaming(); }));

  // What the plugin server does for a plugin's types before finalize() and
  // before the unmap: nothing of theirs may still run when this returns.
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return false; });
  EXPECT_TRUE(reader.isStreaming());
  PhSensorSourceResource::stopWorkersOf(
      [](const PhTypeInfo *) { return true; });
  EXPECT_FALSE(reader.isStreaming());
  reader.disable();
}

// ── Read node ────────────────────────────────────────────────────────────

TEST(PhRfidReadNode, ReportsTheTagAndFiresBothEdges) {
  auto device = std::make_shared<MockReaderDevice>();
  PhRfidReadNode node;
  node.setDevice(asDevice(device));
  node.sceneLoad(); // the device runs while the graph is loaded
  ASSERT_TRUE(waitFor([&] { return device->isStreaming(); }));

  auto outs = node.getOutputs();
  ASSERT_EQ(outs.size(), 5u);
  // Fires are counted by revision, not value: trigger() numbers the pulses
  // with one counter for all of the node's outputs.
  const uint64_t detected0 = outs[3]->revision();
  const uint64_t removed0 = outs[4]->revision();

  node.process();
  EXPECT_FALSE(outs[2]->value().toBool());

  device->presentTag(makeTag("04FEEDFACE"));
  PhRfidTag tag;
  ASSERT_TRUE(waitFor([&] { return currentTag(*device, tag); }));

  node.process();
  EXPECT_EQ(outs[0]->value().toString(), "04FEEDFACE");
  EXPECT_EQ(outs[1]->value().toString(), "Mifare1K");
  EXPECT_TRUE(outs[2]->value().toBool());
  EXPECT_EQ(outs[3]->revision(), detected0 + 1);
  EXPECT_EQ(outs[4]->revision(), removed0);

  // Nothing changed: the exec pin must not fire again.
  node.process();
  EXPECT_EQ(outs[3]->revision(), detected0 + 1);

  device->removeTag();
  ASSERT_TRUE(waitFor([&] { return !currentTag(*device, tag); }));

  node.process();
  EXPECT_FALSE(outs[2]->value().toBool());
  // The identity survives the departure, so a graph can act on it.
  EXPECT_EQ(outs[0]->value().toString(), "04FEEDFACE");
  EXPECT_EQ(outs[4]->revision(), removed0 + 1);
  EXPECT_EQ(outs[3]->revision(), detected0 + 1);

  node.sceneUnload();
  EXPECT_FALSE(device->isStreaming());
}

TEST(PhRfidReadNode, AQuickTapBetweenStepsFiresBothEdges) {
  auto device = std::make_shared<MockReaderDevice>();
  PhRfidReadNode node;
  node.setDevice(asDevice(device));
  node.sceneLoad();
  ASSERT_TRUE(waitFor([&] { return device->isStreaming(); }));
  node.process();
  auto outs = node.getOutputs();
  const uint64_t detected0 = outs[3]->revision();
  const uint64_t removed0 = outs[4]->revision();

  auto tags = device->find<PhTagSensor>();
  device->presentTag(makeTag("04TAP"));
  ASSERT_TRUE(waitFor([&] { return tags->frameCount() == 1; }));
  device->removeTag();
  ASSERT_TRUE(waitFor([&] { return tags->frameCount() == 2; }));

  node.process(); // one step, both edges
  EXPECT_EQ(outs[3]->revision(), detected0 + 1);
  EXPECT_EQ(outs[4]->revision(), removed0 + 1);
  EXPECT_FALSE(outs[2]->value().toBool());
  EXPECT_EQ(outs[0]->value().toString(), "04TAP");
  node.sceneUnload();
}

TEST(PhRfidReadNode, IsATagSensorNode) {
  auto device = std::make_shared<MockReaderDevice>();
  PhRfidReadNode node;
  node.setDevice(asDevice(device));
  EXPECT_EQ(node.sensorKind(), PhTagSensor::kKind);
  EXPECT_EQ(node.getSensorListStr(), "Tag");
  EXPECT_TRUE(PhTypeChain::derivesFrom("RfidReadNode", "SensorNode"));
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

  const PhRfidKeyBytes resolved =
      phRfidResolveKey({PhRfidKeyKind::MifareB, "door"});
  EXPECT_EQ(resolved.kind, PhRfidKeyKind::MifareB); // the kind is the node's
  EXPECT_EQ(resolved.bytes, std::string("\xA0\xA1\xA2\xA3\xA4\xA5", 6));

  // No name is the factory default, which is not a secret and not stored.
  EXPECT_TRUE(phRfidResolveKey({PhRfidKeyKind::MifareA, ""}).bytes.empty());
  // A name nobody set on this machine, and a value that is not hex, both fall
  // back rather than passing junk to the card.
  EXPECT_TRUE(
      phRfidResolveKey({PhRfidKeyKind::MifareA, "nosuch"}).bytes.empty());
  EXPECT_TRUE(phRfidResolveKey({PhRfidKeyKind::MifareA, "bad"}).bytes.empty());

  section->keys.clear();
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
  auto device = std::make_shared<MockReaderDevice>();
  std::string memory(64, '\0');
  memory.replace(16, 5, "HELLO");
  device->presentTag(makeTag("0406"), memory);

  PhRfidBlockReadNode read;
  read.setDevice(asDevice(device));
  read.sceneLoad();
  read.sceneStart();
  PhRfidTag present;
  ASSERT_TRUE(waitFor([&] { return currentTag(*device, present); }));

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

  // A second node on the same device shares the one reader.
  PhRfidBlockWriteNode write;
  write.setDevice(asDevice(device));
  write.sceneLoad();
  write.sceneStart();

  auto wins = write.getInputs();
  ASSERT_EQ(wins.size(), 3u);
  write.process();
  wins[1]->setValue(PhVariant(2));
  wins[2]->setValue(PhVariant(std::string(16, 'W')));
  wins[0]->setValue(PhVariant(1));
  runAsync(write);

  auto wouts = write.getOutputs();
  EXPECT_GT(wouts[0]->value().toInteger(), 0); // done
  EXPECT_EQ(device->memory().substr(32, 16), std::string(16, 'W'));
  EXPECT_EQ(device->opens.load(), 1);

  write.sceneStop();
  write.sceneUnload();
  read.sceneStop();
  read.sceneUnload();
}

TEST(PhRfidBlockNode, FailsWithNoTagRatherThanHanging) {
  auto device = std::make_shared<MockReaderDevice>();
  PhRfidBlockReadNode read;
  read.setDevice(asDevice(device));
  read.sceneLoad();
  read.sceneStart();
  ASSERT_TRUE(waitFor([&] { return device->isStreaming(); }));

  auto ins = read.getInputs();
  read.process();
  ins[0]->setValue(PhVariant(1));
  runAsync(read);

  auto outs = read.getOutputs();
  EXPECT_EQ(outs[1]->value().toInteger(), 0); // done never fired
  EXPECT_GT(outs[2]->value().toInteger(), 0); // failed did

  read.sceneStop();
  read.sceneUnload();
}

TEST(PhRfidBlockNode, FailsWithNoDeviceRatherThanHanging) {
  PhRfidBlockReadNode read;
  read.sceneLoad();
  read.sceneStart();
  auto ins = read.getInputs();
  read.process();
  ins[0]->setValue(PhVariant(1));
  read.process();
  EXPECT_FALSE(read.running());                            // never launched
  EXPECT_GT(read.getOutputs()[2]->value().toInteger(), 0); // failed
  read.sceneStop();
  read.sceneUnload();
}

TEST(PhRfidNdefNode, WritesAMessageAnotherNodeThenReads) {
  auto device = std::make_shared<MockReaderDevice>();
  // A blank NTAG that has been formatted for NDEF.
  std::string memory(128, '\0');
  memory[12] = static_cast<char>(phNdefType2Magic);
  device->presentTag(makeNtag(), memory);

  PhRfidNdefWriteNode write;
  write.setDevice(asDevice(device));
  write.sceneLoad();
  write.sceneStart();

  // The node reads the tag's layout from the field, so the card has to be there
  // before the trigger -- which is what wiring "write" to "detected" gives you.
  PhRfidTag present;
  ASSERT_TRUE(waitFor([&] { return currentTag(*device, present); }));

  auto wins = write.getInputs();
  ASSERT_EQ(wins.size(), 3u);
  write.process();
  wins[1]->setValue(PhVariant(std::string("scan me")));
  wins[2]->setValue(PhVariant(std::string("https://example.com/a")));
  wins[0]->setValue(PhVariant(1));
  runAsync(write);
  EXPECT_GT(write.getOutputs()[0]->value().toInteger(), 0); // done
  write.sceneStop();
  write.sceneUnload();

  PhRfidNdefReadNode read;
  read.setDevice(asDevice(device));
  read.sceneLoad();
  read.sceneStart();
  // The write node was the last user, so the reader closed and reopened here:
  // its view of the field starts empty again.
  ASSERT_TRUE(waitFor([&] { return currentTag(*device, present); }));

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
  read.sceneStop();
  read.sceneUnload();
}

TEST(PhRfidNdefNode, RefusesACardItCannotAddressAsPages) {
  auto device = std::make_shared<MockReaderDevice>();
  // Mifare Classic: 16-byte blocks and a MAD sector, which is not decoded.
  device->presentTag(makeTag("0407"), std::string(64, '\0'));

  PhRfidNdefReadNode read;
  read.setDevice(asDevice(device));
  read.sceneLoad();
  read.sceneStart();
  PhRfidTag present;
  ASSERT_TRUE(waitFor([&] { return currentTag(*device, present); }));

  auto ins = read.getInputs();
  read.process();
  ins[0]->setValue(PhVariant(1));
  read.process();
  EXPECT_FALSE(read.running());                            // never launched
  EXPECT_EQ(read.getOutputs()[3]->value().toInteger(), 0); // done
  // The trigger was consumed, so it is answered rather than swallowed.
  EXPECT_GT(read.getOutputs()[4]->value().toInteger(), 0); // failed

  read.sceneStop();
  read.sceneUnload();
}

TEST(PhRfidAccessNode, MemoryNodesInheritTheDeviceAndKeyProperties) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("RfidBlockReadNode");
  ASSERT_NE(type, nullptr);

  // Declared once on PhRfidAccessNode, so the lookup has to walk the bases --
  // which is what the property panel does when it draws one of these.
  PhRfidBlockReadNode node;
  void *adjusted = nullptr;
  PhPropertyInfo *device = type->findProperty("device", &node, &adjusted);
  ASSERT_NE(device, nullptr);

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
