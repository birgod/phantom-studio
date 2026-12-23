#include <device/sensor/PhTrackedObjects.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphPort.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhPsnNodes.hpp"
#include "PhPsnReceiverResource.hpp"
#include "PhPsnSenderResource.hpp"
#include "PhPsnTrackerComponent3d.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

// No tracking system is needed: the packets here are spelled out from the
// protocol's description (2.03) and sent over the loopback.
namespace {

constexpr int64_t kMs = 1'000'000;
constexpr float kPi = std::numbers::pi_v<float>;

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (const int value : values)
    out.push_back(static_cast<char>(value));
  return out;
}

const std::string kSpelledData = bytes({
    0x55, 0x67, 0x3C, 0x80,                         // packet, 60 bytes
    0x00, 0x00, 0x0C, 0x00,                         // its header, 12
    0x40, 0xE2, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, // 123456 us
    0x02, 0x03, 0x07, 0x01,                         // 2.3, frame 7, 1 packet
    0x01, 0x00, 0x28, 0x80,                         // trackers, 40
    0x2A, 0x00, 0x24, 0x80,                         // number 42, 36
    0x00, 0x00, 0x0C, 0x00,                         // position, 12
    0x00, 0x00, 0xC0, 0x3F,                         // 1.5
    0x00, 0x00, 0x00, 0x40,                         // 2
    0x00, 0x00, 0x80, 0xC0,                         // -4
    0x03, 0x00, 0x04, 0x00,                         // validity, 4
    0x00, 0x00, 0x80, 0x3F,                         // 1
    0x06, 0x00, 0x08, 0x00,                         // time, 8
    0x39, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 12345 us
});

const std::string kSpelledInfo = bytes({
    0x56, 0x67, 0x29, 0x80,                         // packet, 41
    0x00, 0x00, 0x0C, 0x00,                         // its header, 12
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 1 us
    0x02, 0x03, 0x01, 0x01,                         // 2.3, frame 1, 1 packet
    0x01, 0x00, 0x05, 0x00, 'S',  't',  'a',  'g',  'e', // the system, 5
    0x02, 0x00, 0x0C, 0x80,                              // trackers, 12
    0x2A, 0x00, 0x08, 0x80,                              // number 42, 8
    0x00, 0x00, 0x04, 0x00, 'A',  'n',  'n',  'a',       // its name, 4
});

PhPsnTracker at(int id, float x, float y = 0.0f, float z = 0.0f) {
  PhPsnTracker tracker;
  tracker.id = id;
  tracker.position = PhVector3f(x, y, z);
  return tracker;
}

std::string dataPacket(int frame, uint64_t timestampUs,
                       const std::vector<PhPsnTracker> &trackers,
                       int packets = 1) {
  PhPsnHeader header;
  header.frameId = frame;
  header.timestampUs = timestampUs;
  std::string packet = phPsnWriteData(header, trackers).front();
  packet[19] = static_cast<char>(packets); // one of several
  return packet;
}

std::string infoPacket(const std::string &system,
                       const std::map<int, std::string> &names) {
  return phPsnWriteInfo({}, system, names).front();
}

PhEndpoint endpoint(const char *address, uint16_t port = 5000) {
  return PhEndpoint(*PhIpAddress::fromString(address), port);
}

bool eventually(const std::function<bool()> &done,
                std::chrono::milliseconds within = 4s) {
  const auto end = std::chrono::steady_clock::now() + within;
  while (std::chrono::steady_clock::now() < end) {
    if (done())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return done();
}

uint16_t freePort() {
  PhUdpSocket probe;
  probe.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  return probe.localEndpoint().port();
}

// ── The packets ────────────────────────────────────────────────────────────

TEST(PhPsn, ReadsPositionsAsTheProtocolSpellsThem) {
  const auto packet = phPsnRead(kSpelledData);
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->kind, PhPsnPacket::Kind::Data);
  EXPECT_EQ(packet->header.timestampUs, 123456u);
  EXPECT_EQ(packet->header.versionHigh, 2);
  EXPECT_EQ(packet->header.versionLow, 3);
  EXPECT_EQ(packet->header.frameId, 7);
  EXPECT_EQ(packet->header.packets, 1);
  ASSERT_EQ(packet->trackers.size(), 1u);
  const auto &tracker = packet->trackers.front();
  EXPECT_EQ(tracker.id, 42);
  ASSERT_TRUE(tracker.position);
  EXPECT_EQ(*tracker.position, PhVector3f(1.5f, 2.0f, -4.0f));
  EXPECT_EQ(tracker.validity, 1.0f);
  EXPECT_EQ(tracker.timestampUs, 12345u);
  EXPECT_FALSE(tracker.velocity);
  EXPECT_FALSE(tracker.orientation);

  // And writes the very same.
  const auto written = phPsnWriteData(packet->header, packet->trackers);
  ASSERT_EQ(written.size(), 1u);
  EXPECT_EQ(written.front(), kSpelledData);
}

TEST(PhPsn, ReadsNamesAsTheProtocolSpellsThem) {
  const auto packet = phPsnRead(kSpelledInfo);
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->kind, PhPsnPacket::Kind::Info);
  EXPECT_EQ(packet->system, "Stage");
  ASSERT_EQ(packet->names.size(), 1u);
  EXPECT_EQ(packet->names.front(), std::pair(42, std::string("Anna")));

  const auto written = phPsnWriteInfo(packet->header, "Stage", {{42, "Anna"}});
  ASSERT_EQ(written.size(), 1u);
  EXPECT_EQ(written.front(), kSpelledInfo);
}

TEST(PhPsn, StepsOverWhatItDoesNotKnow) {
  // A chunk of a kind to come, before the ones it knows, at each level.
  const std::string strange = bytes({0x63, 0x00, 0x03, 0x00, 1, 2, 3});
  std::string data = kSpelledData;
  data.insert(28, strange); // in the tracker
  data.insert(4, strange);  // in the packet
  data[2] = static_cast<char>(data[2] + 14);
  data[20 + 7 + 2] = static_cast<char>(data[20 + 7 + 2] + 7);
  data[24 + 7 + 2] = static_cast<char>(data[24 + 7 + 2] + 7);
  const auto packet = phPsnRead(data);
  ASSERT_TRUE(packet);
  ASSERT_EQ(packet->trackers.size(), 1u);
  EXPECT_EQ(packet->header.frameId, 7);
  EXPECT_EQ(packet->trackers.front().position, PhVector3f(1.5f, 2.0f, -4.0f));
}

TEST(PhPsn, RefusesWhatIsCutShortOrIsNotIt) {
  for (size_t length = 0; length < kSpelledData.size(); ++length)
    EXPECT_FALSE(phPsnRead(std::string_view(kSpelledData).substr(0, length)))
        << length;
  EXPECT_FALSE(phPsnRead("Hello, is this a tracker? No, it is not."));
  // Lengths that reach past their parent give what is there.
  std::string lying = kSpelledData;
  lying[30] = 0x7F; // the position's
  const auto packet = phPsnRead(lying);
  ASSERT_TRUE(packet);
  ASSERT_EQ(packet->trackers.size(), 1u);
  EXPECT_FALSE(packet->trackers.front().position);
  // A position that is not a number is none.
  std::string nan = kSpelledData;
  nan[34] = static_cast<char>(0xC0);
  nan[35] = 0x7F;
  EXPECT_FALSE(phPsnRead(nan)->trackers.front().position);

  EXPECT_EQ(phPsnRead(bytes({0x54, 0x67, 0, 0}))->kind, PhPsnPacket::Kind::Old);
  EXPECT_EQ(phPsnRead("<PSN> <c> 1 </c> </PSN>")->kind, PhPsnPacket::Kind::Old);
}

TEST(PhPsn, ManyTrackersTakeSeveralPackets) {
  std::vector<PhPsnTracker> trackers;
  std::map<int, std::string> names;
  for (int id = 1; id <= 100; ++id) {
    PhPsnTracker tracker = at(id, static_cast<float>(id), 1.0f, 2.0f);
    tracker.velocity = PhVector3f(1, 2, 3);
    tracker.orientation = PhVector3f(0, 1, 0);
    tracker.acceleration = PhVector3f(4, 5, 6);
    tracker.target = PhVector3f(7, 8, 9);
    tracker.validity = 0.5f;
    tracker.timestampUs = 1u << 20;
    trackers.push_back(tracker);
    names[id] = std::string(40, 'n') + std::to_string(id);
  }
  const auto packets = phPsnWriteData({}, trackers);
  EXPECT_GT(packets.size(), 5u);
  std::vector<PhPsnTracker> read;
  for (const auto &packet : packets) {
    EXPECT_LE(packet.size(), 1472u);
    const auto part = phPsnRead(packet);
    ASSERT_TRUE(part);
    EXPECT_EQ(part->header.packets, static_cast<int>(packets.size()));
    read.insert(read.end(), part->trackers.begin(), part->trackers.end());
  }
  ASSERT_EQ(read.size(), trackers.size());
  EXPECT_EQ(read[99].id, 100);
  EXPECT_EQ(read[99].position, trackers[99].position);
  EXPECT_EQ(read[99].velocity, trackers[99].velocity);
  EXPECT_EQ(read[99].orientation, trackers[99].orientation);
  EXPECT_EQ(read[99].acceleration, trackers[99].acceleration);
  EXPECT_EQ(read[99].target, trackers[99].target);
  EXPECT_EQ(read[99].validity, 0.5f);

  std::map<int, std::string> named;
  for (const auto &packet : phPsnWriteInfo({}, "Stage", names)) {
    EXPECT_LE(packet.size(), 1472u);
    const auto part = phPsnRead(packet);
    ASSERT_TRUE(part);
    named.insert(part->names.begin(), part->names.end());
  }
  EXPECT_EQ(named, names);

  // None is said as well: whoever was there is gone.
  const auto empty = phPsnWriteData({}, {});
  ASSERT_EQ(empty.size(), 1u);
  EXPECT_TRUE(phPsnRead(empty.front())->trackers.empty());
}

TEST(PhPsn, AnOrientationIsAnAxisAsLongAsItsAngle) {
  const PhQuaternionf quarter = phPsnRotation(PhVector3f(0, kPi / 2, 0));
  // A node's own yaw: from looking along z to looking along x.
  const PhVector3f forward(
      Eigen::Vector3f(quarter.toEigen() * Eigen::Vector3f::UnitZ()));
  EXPECT_LT((forward - PhVector3f(1, 0, 0)).norm(), 1e-6f);
  EXPECT_NEAR(quarter.toEulerYXZ().y(), kPi / 2, 1e-5f);
  EXPECT_EQ(phPsnRotation(PhVector3f::Zero()).dot(PhQuaternionf::Identity()),
            1.0f);
  for (const PhVector3f &angles :
       {PhVector3f(0.3f, 2.5f, -0.2f), PhVector3f(-1.2f, -3.0f, 1.0f),
        PhVector3f(0, 0, 0), PhVector3f(0, kPi, 0)}) {
    const PhQuaternionf rotation = PhQuaternionf::fromEulerYXZ(angles);
    EXPECT_GT(std::abs(phPsnRotation(phPsnOrientation(rotation)).dot(rotation)),
              1.0f - 1e-5f);
  }
}

TEST(PhPsn, ATrackerIsAskedForByNumberOrName) {
  EXPECT_TRUE(PhPsnTrackerKey(" 42\r").isFor(42, "Anna"));
  EXPECT_FALSE(PhPsnTrackerKey("42").isFor(4, "42"));
  EXPECT_TRUE(PhPsnTrackerKey("Anna").isFor(42, "Anna"));
  EXPECT_FALSE(PhPsnTrackerKey("Anna").isFor(42, ""));
  EXPECT_TRUE(PhPsnTrackerKey("3rd violin").isFor(9, "3rd violin"));
  EXPECT_TRUE(PhPsnTrackerKey("  ").isEmpty());
  EXPECT_FALSE(PhPsnTrackerKey("").isFor(0, ""));
}

// ── Frames, servers and who is lost ────────────────────────────────────────

TEST(PhPsnTracking, AFrameIsWholeOnceAllItsPacketsCame) {
  PhPsnTracking tracking;
  const auto from = endpoint("10.0.0.5");
  EXPECT_FALSE(tracking.take(dataPacket(1, 1000, {at(1, 1.0f)}, 2), from, kMs));
  EXPECT_TRUE(tracking.trackers().empty());
  // The same once more, by another network, is not the second.
  EXPECT_FALSE(tracking.take(dataPacket(1, 1000, {at(1, 1.0f)}, 2), from, kMs));
  EXPECT_TRUE(tracking.take(dataPacket(1, 1001, {at(2, 2.0f)}, 2), from, kMs));
  EXPECT_EQ(tracking.trackers().size(), 2u);
  EXPECT_EQ(tracking.updated(), (std::vector<int>{1, 2}));
  EXPECT_FALSE(tracking.take(dataPacket(1, 1001, {at(2, 9.0f)}, 2), from, kMs));

  // A frame that lost a packet counts for what it brought.
  EXPECT_FALSE(
      tracking.take(dataPacket(2, 2000, {at(1, 5.0f)}, 2), from, 2 * kMs));
  EXPECT_TRUE(
      tracking.take(dataPacket(3, 3000, {at(2, 6.0f)}, 2), from, 3 * kMs));
  EXPECT_FLOAT_EQ(tracking.trackers().at(1).position.x(), 5.0f);
  // One overtaken on the way is old.
  EXPECT_FALSE(
      tracking.take(dataPacket(2, 2001, {at(2, 7.0f)}, 2), from, 3 * kMs));
  EXPECT_TRUE(
      tracking.take(dataPacket(3, 3001, {at(1, 8.0f)}, 2), from, 3 * kMs));
  EXPECT_FLOAT_EQ(tracking.trackers().at(1).position.x(), 8.0f);
  EXPECT_FLOAT_EQ(tracking.trackers().at(2).position.x(), 6.0f);

  // A server started again counts from the beginning.
  tracking.take(dataPacket(4, 9'000'000, {at(1, 1.0f)}), from, 4 * kMs);
  EXPECT_TRUE(tracking.take(dataPacket(1, 10, {at(1, 3.0f)}), from, 5 * kMs));
  EXPECT_FLOAT_EQ(tracking.trackers().at(1).position.x(), 3.0f);
}

TEST(PhPsnTracking, WhoIsNotSeenStaysWhereTheyWere) {
  PhPsnTracking tracking;
  const auto from = endpoint("10.0.0.5");
  PhPsnTracker anna = at(1, 1.0f);
  anna.validity = 1.0f;
  EXPECT_TRUE(
      tracking.take(dataPacket(1, 1000, {anna, at(2, 2.0f)}), from, kMs));
  EXPECT_TRUE(tracking.trackers().at(1).tracked);
  anna.position = PhVector3f::Zero();
  anna.validity = 0.0f;
  EXPECT_TRUE(
      tracking.take(dataPacket(2, 2000, {anna, at(2, 2.5f)}), from, 2 * kMs));
  EXPECT_FALSE(tracking.trackers().at(1).tracked);
  EXPECT_FLOAT_EQ(tracking.trackers().at(1).position.x(), 1.0f);
  EXPECT_EQ(tracking.updated(), std::vector<int>{2});

  // Left out of a frame, still there; for longer, lost; then forgotten.
  int64_t now = 2 * kMs;
  int frame = 3;
  const auto go = [&](int64_t until) {
    bool changed = false;
    for (; now < until; now += 10 * kMs, ++frame) {
      tracking.take(dataPacket(frame & 0xFF, static_cast<uint64_t>(now / 1000),
                               {at(3, 3.0f)}),
                    from, now);
      changed |= tracking.expire(now);
    }
    return changed;
  };
  EXPECT_FALSE(go(200 * kMs));
  EXPECT_TRUE(tracking.trackers().at(2).tracked);
  EXPECT_TRUE(go(300 * kMs));
  EXPECT_FALSE(tracking.trackers().at(2).tracked);
  EXPECT_TRUE(go(1100 * kMs));
  EXPECT_EQ(tracking.trackers().size(), 1u);
  EXPECT_TRUE(tracking.isFollowing());
  EXPECT_TRUE(tracking.expire(now + 1100 * kMs));
  EXPECT_FALSE(tracking.isFollowing());
  EXPECT_TRUE(tracking.trackers().empty());
}

TEST(PhPsnTracking, FollowsOneOfSeveralServers) {
  PhPsnTracking tracking;
  const auto one = endpoint("10.0.0.5");
  const auto two = endpoint("10.0.0.6");
  tracking.take(infoPacket("Front", {{1, "Anna"}}), one, kMs);
  EXPECT_TRUE(tracking.take(dataPacket(1, 1000, {at(1, 1.0f)}), one, kMs));
  EXPECT_FALSE(tracking.take(dataPacket(9, 50, {at(1, 7.0f)}), two, kMs));
  EXPECT_EQ(tracking.trackers().at(1).name, "Anna");
  EXPECT_EQ(tracking.following(), "'Front' (10.0.0.5)");
  EXPECT_EQ(tracking.others(), "10.0.0.6");

  // Named, by its address or by what it calls itself -- from another port than
  // it sends positions from.
  tracking.setServer("Back");
  EXPECT_FALSE(tracking.take(dataPacket(2, 2000, {at(1, 1.0f)}), one, kMs));
  EXPECT_FALSE(tracking.take(dataPacket(10, 60, {at(1, 7.0f)}), two, kMs));
  EXPECT_FALSE(tracking.isFollowing());
  tracking.take(infoPacket("Back", {{1, "Bob"}}), endpoint("10.0.0.6", 6000),
                kMs);
  EXPECT_TRUE(tracking.take(dataPacket(11, 70, {at(1, 7.0f)}), two, kMs));
  EXPECT_EQ(tracking.trackers().at(1).name, "Bob");
  EXPECT_EQ(tracking.following(), "'Back' (10.0.0.6)");
  tracking.setServer("10.0.0.5");
  EXPECT_TRUE(tracking.take(dataPacket(3, 3000, {at(1, 1.0f)}), one, kMs));

  EXPECT_FALSE(tracking.take("<PSN> </PSN>", endpoint("10.0.0.7"), kMs));
  EXPECT_EQ(tracking.old(), "10.0.0.7");
}

// ── The receiver ───────────────────────────────────────────────────────────

struct PhPsnReceiverTest : testing::Test {
  PhNetworkServer server;
  std::shared_ptr<PhPsnReceiverResource> receiver =
      std::make_shared<PhPsnReceiverResource>();
  PhUdpSocket socket;
  uint16_t port = 0;
  int frame = 0;

  void SetUp() override {
    ASSERT_TRUE(server.initialize());
    port = freePort();
    receiver->setNetworkServer(&server);
    receiver->setGroup(""); // nothing leaves this computer
    receiver->setPort(port);
    receiver->enable();
    ASSERT_TRUE(says("nothing heard yet")) << receiver->status().message;
    socket.open();
  }
  void TearDown() override {
    receiver->disable();
    server.finalize();
  }
  bool says(const std::string &text) {
    return eventually([&] {
      return receiver->status().message.find(text) != std::string::npos;
    });
  }
  void send(const std::string &packet) {
    socket.sendTo(packet.data(), packet.size(),
                  PhEndpoint(PhIpAddress::loopback(), port));
  }
  void send(const std::vector<PhPsnTracker> &trackers) {
    ++frame;
    send(dataPacket(frame & 0xFF, static_cast<uint64_t>(frame) * 1000,
                    trackers));
  }
  // Goes on sending until it is so.
  bool sending(const std::vector<PhPsnTracker> &trackers,
               const std::function<bool()> &done) {
    return eventually([&] {
      send(trackers);
      std::this_thread::sleep_for(5ms);
      return done();
    });
  }
};

TEST_F(PhPsnReceiverTest, AllItHearsIsOneSensorAndThoseListedOneEach) {
  receiver->setTrackers("Anna\n\n 7 \nAnna\n");
  EXPECT_EQ(
      receiver->sensorNames(),
      (std::vector<std::string>{"Objects/Trackers", "Pose/Anna", "Pose/7"}));
  const auto anna = receiver->find<PhPoseSensor>("Anna");
  const auto seven = receiver->find<PhPoseSensor>("7");

  PhPsnTracker singer = at(3, 1.0f, 1.7f, 4.0f);
  singer.velocity = PhVector3f(0.5f, 0, 0);
  singer.orientation = PhVector3f(0, kPi / 2, 0);
  singer.timestampUs = 5000;
  PhPsnTracker lift = at(7, -2.0f, 0.5f, 6.0f);
  lift.velocity = PhVector3f::Zero();
  send(infoPacket("Stage", {{3, "Anna"}, {7, "Lift"}}));
  ASSERT_TRUE(sending({singer, lift}, [&] {
    return anna->frameCount() > 0 && seven->frameCount() > 0;
  }));
  const auto pose = anna->latest();
  EXPECT_EQ(pose->position, PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_NEAR(pose->rotation.toEulerYXZ().y(), kPi / 2, 1e-4f);
  EXPECT_EQ(pose->stamp.deviceTimeNs, 5'000'000);
  EXPECT_EQ(seven->latest()->position, PhVector3f(-2.0f, 0.5f, 6.0f));

  const auto objects = receiver->find<PhObjectSensor>()->latest();
  ASSERT_EQ(objects->objects.size(), 2u);
  EXPECT_EQ(objects->objects[0].id, 3);
  EXPECT_EQ(objects->objects[0].label, "Anna");
  EXPECT_EQ(objects->objects[0].position, PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_NEAR(objects->objects[0].yaw, kPi / 2, 1e-4f);
  EXPECT_EQ(objects->objects[0].motion, PhObjectMotion::Moving);
  EXPECT_EQ(objects->objects[1].motion, PhObjectMotion::Stopped);
  EXPECT_TRUE(sending({singer, lift}, [&] { return receiver->isStreaming(); }));
  EXPECT_EQ(receiver->trackerOptions(), "Anna\nLift");
  ASSERT_TRUE(receiver->tracker(PhPsnTrackerKey("Lift")));
  EXPECT_FALSE(receiver->tracker(PhPsnTrackerKey("Bob")));

  // A sensor still listed is the same one.
  receiver->setTrackers("7\nLift");
  EXPECT_EQ(receiver->find<PhPoseSensor>("7"), seven);
  EXPECT_EQ(receiver->find<PhPoseSensor>("Anna"), nullptr);

  // And once nobody sends, nobody is there.
  EXPECT_TRUE(eventually([&] {
    return receiver->find<PhObjectSensor>()->latest()->objects.empty();
  }));
  EXPECT_TRUE(says("gone quiet"));
  EXPECT_TRUE(eventually([&] { return !receiver->isStreaming(); }));
}

TEST_F(PhPsnReceiverTest, SaysWhatIsWrong) {
  const auto told = [&](const std::string &text) {
    return sending({at(3, 1.0f), at(5, 2.0f)}, [&] {
      return receiver->status().message.find(text) != std::string::npos;
    });
  };
  send(infoPacket("Stage", {{3, "Anna"}}));
  EXPECT_TRUE(told("From 'Stage' (127.0.0.1)")) << receiver->status().message;
  EXPECT_TRUE(told("3 Anna, 5")) << receiver->status().message;
  receiver->setTrackers("Bob");
  EXPECT_TRUE(told("No tracker 'Bob' is heard, only 3 Anna, 5."))
      << receiver->status().message;
  EXPECT_EQ(receiver->status().severity, PhSeverity::Warning);
  receiver->setTrackers("");
  receiver->listHeard();
  EXPECT_EQ(receiver->trackers(), "Anna\n5");
  receiver->listHeard();
  EXPECT_EQ(receiver->trackers(), "Anna\n5");
  EXPECT_EQ(receiver->find<PhObjectSensor>()->latest()->objects.size(), 2u);
  receiver->setServer("Elsewhere");
  EXPECT_TRUE(receiver->find<PhObjectSensor>()->latest()->objects.empty())
      << "another's trackers are not there any more";
  EXPECT_TRUE(told("'Elsewhere' is not heard. There is 'Stage'"))
      << receiver->status().message;
  receiver->setGroup("10.0.0.1");
  EXPECT_TRUE(says("is not a multicast address")) << receiver->status().message;
}

TEST_F(PhPsnReceiverTest, SaysWhenAServerSpeaksTheOldVersion) {
  EXPECT_TRUE(eventually([&] {
    send("<PSN> <c> 1 </c> </PSN>");
    return receiver->status().message.find("another version") !=
           std::string::npos;
  }));
}

TEST_F(PhPsnReceiverTest, ANodeOfASceneFollowsATracker) {
  receiver->setTrackers("3");
  PhNode3d world{"World"};
  PhNode3d *stage = world.createChild("Stage");
  stage->transform().setPosition(PhVector3f(10.0f, 0.0f, 0.0f));
  PhNode3d *node = stage->createChild("Singer");
  auto component = std::make_shared<PhTrackedPoseComponent3d>();
  node->addComponent(component);
  component->setDevice(PhRef<PhSensorSourceResource>(receiver));
  component->setSensor("3");
  world.loadNode();
  ASSERT_TRUE(sending({at(3, 1.0f, 1.7f, 4.0f)}, [&] {
    return receiver->find<PhPoseSensor>("3")->frameCount() > 0;
  }));
  component->updateNodeContent();
  const PhMatrix4f where = node->worldMatrix();
  EXPECT_NEAR(where(0, 3), 11.0f, 1e-5f);
  EXPECT_NEAR(where(1, 3), 1.7f, 1e-5f);
  EXPECT_NEAR(where(2, 3), 4.0f, 1e-5f);
  world.unloadNode();
}

TEST_F(PhPsnReceiverTest, AGraphHearsOfOneComingAndGoing) {
  auto graph = std::make_shared<PhGraph>();
  auto node = std::make_shared<PhPsnTrackerNode>();
  graph->addNode(node);
  node->setReceiver(receiver);
  node->setTracker("Anna");
  node->startNode();
  const auto fired = [&](const char *pin) {
    return node->findOutput(pin)->revision();
  };
  const auto read = [&](const char *pin) {
    return *node->findOutput(pin)->value().getAs<PhVector3f>();
  };
  const auto found = fired("found");
  const auto lost = fired("lost");
  node->process();
  EXPECT_FALSE(node->findOutput("tracked")->value().toBool());
  EXPECT_EQ(fired("found"), found);

  PhPsnTracker anna = at(3, 1.0f, 1.7f, 4.0f);
  anna.velocity = PhVector3f(0.5f, 0, 0);
  anna.orientation = PhVector3f(0, kPi / 2, 0);
  send(infoPacket("Stage", {{3, "Anna"}}));
  ASSERT_TRUE(sending({anna, at(4, 9.0f)}, [&] {
    node->process();
    return fired("found") != found;
  }));
  EXPECT_EQ(read("position"), PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_NEAR(read("rotation").y(), 90.0f, 1e-2f);
  EXPECT_EQ(read("velocity"), PhVector3f(0.5f, 0, 0));
  EXPECT_EQ(node->findOutput("id")->value().toReal(), 3.0);
  EXPECT_EQ(fired("lost"), lost);
  EXPECT_EQ(node->trackerOptions(), "Anna\n4");

  // Lost, it stays where it was, and stands still.
  ASSERT_TRUE(sending({at(4, 9.0f)}, [&] {
    node->process();
    return fired("lost") != lost;
  }));
  EXPECT_EQ(read("position"), PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_EQ(read("velocity"), PhVector3f::Zero());

  // Another by the input, which takes the setting's place.
  const auto before = fired("found");
  node->findInput("tracker")->setValue(PhVariant(std::string("4")));
  ASSERT_TRUE(sending({at(4, 9.0f)}, [&] {
    node->process();
    return fired("found") != before;
  }));
  EXPECT_EQ(read("position"), PhVector3f(9.0f, 0, 0));
  node->stopNode();
}

// ── The sender ─────────────────────────────────────────────────────────────

struct PhPsnSenderTest : PhPsnReceiverTest {
  std::shared_ptr<PhPsnSenderResource> sender =
      std::make_shared<PhPsnSenderResource>();

  void SetUp() override {
    PhPsnReceiverTest::SetUp();
    sender->setHost("127.0.0.1");
    sender->setPort(port);
    sender->setSystemName("Phantom");
    sender->setRate(200.0);
    sender->enable();
  }
  void TearDown() override {
    sender->disable();
    PhPsnReceiverTest::TearDown();
  }
  std::optional<PhPsnTracked> heard(const std::string &tracker) {
    const auto found = receiver->tracker(PhPsnTrackerKey(tracker));
    return found && found->tracked ? found : std::nullopt;
  }
};

TEST_F(PhPsnSenderTest, ANodeIsHeardWhereItIsFromItsOrigin) {
  PhNode3d world{"World"};
  PhNode3d *stage = world.createChild("Stage");
  stage->transform().setPosition(PhVector3f(10.0f, 0.0f, 5.0f));
  stage->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, 1.0f, 0.0f)));
  PhNode3d *node = world.createChild("Singer");
  node->transform().setPosition(PhVector3f(11.0f, 1.5f, 6.0f));
  node->transform().setRotation(
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.3f, 2.5f, -0.2f)));
  node->transform().setScale(PhVector3f(2.0f, 3.0f, 4.0f));
  auto component = std::make_shared<PhPsnTrackerComponent3d>();
  node->addComponent(component);
  component->setTrackerId(12);
  world.loadNode();
  component->lateUpdateContent();
  EXPECT_NE(component->status().message.find("Choose the PSN Sender"),
            std::string::npos);
  component->setSender(PhRef<PhPsnSenderResource>(sender));
  component->setOrigin(PhRef<PhNode3d>(stage));

  ASSERT_TRUE(eventually([&] {
    component->lateUpdateContent();
    return heard("Singer").has_value();
  })) << receiver->status().message;
  const PhMatrix4f expected =
      stage->worldMatrix().inverse() * node->worldMatrix();
  const auto tracker = heard("12");
  ASSERT_TRUE(tracker);
  EXPECT_LT((tracker->position -
             PhVector3f(expected(0, 3), expected(1, 3), expected(2, 3)))
                .norm(),
            1e-4f);
  const PhQuaternionf turned =
      PhQuaternionf::fromEulerYXZ(PhVector3f(0.0f, -1.0f, 0.0f)) *
      node->transform().rotation();
  EXPECT_GT(std::abs(tracker->rotation.dot(turned)), 1.0f - 1e-5f);
  EXPECT_TRUE(says("From 'Phantom' (127.0.0.1)")) << receiver->status().message;
  EXPECT_TRUE(eventually([&] {
    return sender->status().message.find("Sending 1 tracker") !=
           std::string::npos;
  })) << sender->status().message;

  // Its own name, once it is given one.
  component->setTrackerName("Anna");
  EXPECT_TRUE(eventually([&] {
    component->lateUpdateContent();
    return heard("Anna").has_value();
  }));

  // Off, it is not sent; the sender still says that nobody is there.
  component->setEnabled(false);
  EXPECT_TRUE(eventually([&] { return !heard("12"); }));
  EXPECT_EQ(component->status(), PhDiagnostic::notInUse());
  EXPECT_TRUE(eventually([&] { return receiver->isStreaming(); }));
  component->setEnabled(true);
  EXPECT_TRUE(eventually([&] {
    component->lateUpdateContent();
    return heard("12").has_value();
  }));
  node->setActive(false);
  EXPECT_TRUE(eventually([&] { return !heard("12"); }));
  world.unloadNode();
}

TEST_F(PhPsnSenderTest, IsHeardByTheGroupItSendsTo) {
  // By the loopback alone: that is the network both are told to use.
  receiver->setLocalAddress("127.0.0.1");
  receiver->setGroup(kPhPsnGroup);
  sender->setLocalAddress("127.0.0.1");
  sender->setHost(kPhPsnGroup);
  const int owner = 0;
  EXPECT_TRUE(eventually([&] {
    sender->setTracker(&owner, 1, "Singer", PhVector3f(1, 2, 3),
                       PhQuaternionf::Identity());
    return heard("Singer").has_value();
  })) << receiver->status().message
      << sender->status().message;
  EXPECT_NE(sender->status().message.find(kPhPsnGroup), std::string::npos);
}

TEST_F(PhPsnSenderTest, TwoCannotSendAsTheSame) {
  const int first = 0;
  const int second = 0;
  const auto still = PhQuaternionf::Identity();
  const auto both = [&](int number) {
    const bool one =
        sender->setTracker(&first, 1, "First", PhVector3f(1, 0, 0), still);
    const bool two = sender->setTracker(&second, number, "Second",
                                        PhVector3f(2, 0, 0), still);
    return std::pair(one, two);
  };
  EXPECT_EQ(both(1), std::pair(true, false));
  EXPECT_TRUE(eventually([&] {
    both(1);
    return sender->status().severity == PhSeverity::Warning;
  }));
  EXPECT_TRUE(eventually([&] { return heard("First").has_value(); }));
  EXPECT_FALSE(heard("Second"));
  // Another number, and back again; then the first goes, and the number is the
  // second's.
  EXPECT_EQ(both(2), std::pair(true, true));
  EXPECT_TRUE(eventually([&] { return heard("Second").has_value(); }));
  EXPECT_EQ(both(1), std::pair(true, false));
  sender->removeTracker(&first);
  EXPECT_TRUE(eventually([&] {
    const auto tracker = heard("1");
    return tracker && tracker->position == PhVector3f(2, 0, 0);
  }));
  sender->removeTracker(&second);
  sender->removeTracker(&second);
  EXPECT_TRUE(eventually([&] {
    return sender->status().message.find("Nothing to send yet") !=
           std::string::npos;
  }));
}

TEST_F(PhPsnSenderTest, SaysHowFastATrackerMoves) {
  const int owner = 0;
  const auto start = std::chrono::steady_clock::now();
  const auto move = [&] {
    const float seconds =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - start)
            .count();
    sender->setTracker(&owner, 1, "Runner",
                       PhVector3f(2.0f * seconds, 0, -seconds),
                       PhQuaternionf::Identity());
  };
  EXPECT_TRUE(eventually([&] {
    move();
    const auto tracker = heard("1");
    return tracker &&
           (tracker->velocity - PhVector3f(2.0f, 0, -1.0f)).norm() < 0.05f;
  }));
  // Told nothing more, it stands.
  EXPECT_TRUE(eventually([&] {
    const auto tracker = heard("1");
    return tracker && tracker->velocity == PhVector3f::Zero();
  }));
}

TEST_F(PhPsnSenderTest, AGraphSendsAPlace) {
  auto graph = std::make_shared<PhGraph>();
  auto node = std::make_shared<PhPsnSendNode>();
  graph->addNode(node);
  node->setSender(sender);
  node->setTrackerId(30);
  node->setTrackerName("Cursor");
  node->startNode();
  node->process();
  EXPECT_FALSE(node->findOutput("sent")->value().toBool()) << "nothing wired";
  const auto put = [&](const char *pin, float x, float y, float z) {
    node->findInput(pin)->setValue(
        PhVariant(std::make_shared<PhVector3f>(x, y, z)));
  };
  put("position", 1.0f, 2.0f, 3.0f);
  put("rotation", 0.0f, 90.0f, 0.0f);
  ASSERT_TRUE(eventually([&] {
    node->process();
    return heard("Cursor").has_value();
  }));
  EXPECT_TRUE(node->findOutput("sent")->value().toBool());
  EXPECT_EQ(heard("30")->position, PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_NEAR(heard("30")->rotation.toEulerYXZ().y(), kPi / 2, 1e-4f);
  node->stopNode();
  EXPECT_TRUE(eventually([&] { return !heard("30"); }));
}

TEST(PhPsnResources, TheirSettingsAreSaved) {
  const auto again = [](auto &written, auto &read) {
    auto *type =
        PhTypeRegistry::getType<std::remove_reference_t<decltype(written)>>();
    PhReflectionArchive::load(&read, type,
                              PhReflectionArchive::save(&written, type));
  };
  PhPsnReceiverResource receiver;
  receiver.setGroup("239.1.2.3");
  receiver.setPort(5000);
  receiver.setLocalAddress("10.0.0.2");
  receiver.setServer("Stage");
  receiver.setTrackers("Anna\n7");
  PhPsnReceiverResource heard;
  again(receiver, heard);
  EXPECT_EQ(heard.group(), "239.1.2.3");
  EXPECT_EQ(heard.port(), 5000);
  EXPECT_EQ(heard.localAddress(), "10.0.0.2");
  EXPECT_EQ(heard.server(), "Stage");
  EXPECT_EQ(heard.trackers(), "Anna\n7");
  EXPECT_NE(heard.find<PhPoseSensor>("Anna"), nullptr);

  PhPsnSenderResource sender;
  sender.setHost("10.0.0.9");
  sender.setPort(5001);
  sender.setLocalAddress("10.0.0.2");
  sender.setSystemName("Phantom");
  sender.setRate(30.0);
  PhPsnSenderResource told;
  again(sender, told);
  EXPECT_EQ(told.host(), "10.0.0.9");
  EXPECT_EQ(told.port(), 5001);
  EXPECT_EQ(told.localAddress(), "10.0.0.2");
  EXPECT_EQ(told.systemName(), "Phantom");
  EXPECT_EQ(told.rate(), 30.0);
}

} // namespace
