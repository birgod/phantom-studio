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
#include "PhRttrpmReceiverResource.hpp"
#include "PhRttrpmTrackerNode.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

// No tracking system is needed: the packets here are put together from the
// protocol's description (2.4.2.0) and sent over the loopback.
namespace {

constexpr int64_t kMs = 1'000'000;
constexpr double kPi = std::numbers::pi;

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (const int value : values)
    out.push_back(static_cast<char>(value));
  return out;
}

// As the description spells it, big endian: packet 7 with "Anna", at 1.5, -4
// and 2, measured 3 ms before, in the zone "Riser".
const std::string kSpelled = bytes({
    0x41, 0x54, 0x43, 0x34,                         // whole numbers, fractions
    0x00, 0x02,                                     // the header's version
    0x00, 0x00, 0x00, 0x07,                         // packet 7
    0x00,                                           // raw
    0x00, 0x43,                                     // 67 bytes
    0x00, 0x00, 0x00, 0x01,                         // the chapter
    0x01,                                           // 1 module
    0x01, 0x00, 0x31,                               // a trackable, 49
    0x04, 'A',  'n',  'n',  'a',                    // its name
    0x02,                                           // 2 modules
    0x02, 0x00, 0x1D, 0x00, 0x03,                   // centroid, 29; 3 ms
    0x3F, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 1.5
    0xC0, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // -4
    0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 2
    0x22, 0x00, 0x0B, 0x01,                         // zones, 11; one
    0x07, 0x05, 'R',  'i',  's',  'e',  'r',        // 7, its name of 5
});

// Whichever way round, as two switches.
class Writer {
public:
  explicit Writer(bool bigIntegers = true, bool bigFractions = true)
      : _bigIntegers(bigIntegers), _bigFractions(bigFractions) {}

  template <typename T> Writer &integer(T value) {
    return put(value, _bigIntegers);
  }
  template <typename T> Writer &fraction(T value) {
    return put(value, _bigFractions);
  }
  template <typename T> Writer &vector(double x, double y, double z) {
    return fraction(static_cast<T>(x))
        .fraction(static_cast<T>(y))
        .fraction(static_cast<T>(z));
  }
  Writer &text(const std::string &text) {
    _out += text;
    return *this;
  }
  const std::string &out() const { return _out; }

  std::string module(int type, const std::string &content) const {
    return Writer(*this, {})
               .integer(static_cast<uint8_t>(type))
               .integer(static_cast<uint16_t>(content.size() + 3))
               .out() +
           content;
  }
  Writer begin() const { return Writer(*this, {}); }

  std::string trackable(const std::string &name,
                        const std::vector<std::string> &modules) const {
    std::string content;
    for (const auto &module : modules)
      content += module;
    return module(0x51, begin().integer(static_cast<uint8_t>(name.size()))
                                .text(name)
                                .integer(uint32_t{99}) // the cameras' frame
                                .integer(static_cast<uint8_t>(modules.size()))
                                .out() +
                            content);
  }
  std::string packet(uint32_t id, const std::vector<std::string> &trackables,
                     int kind = 0x4334, int format = 0) const {
    std::string content;
    for (const auto &trackable : trackables)
      content += trackable;
    const auto signature = [](int value, bool big) {
      const char high = static_cast<char>(value >> 8);
      const char low = static_cast<char>(value & 0xFF);
      return big ? std::string{high, low} : std::string{low, high};
    };
    return signature(0x4154, _bigIntegers) + signature(kind, _bigFractions) +
           begin()
               .integer(uint16_t{2})
               .integer(id)
               .integer(static_cast<uint8_t>(format))
               .integer(static_cast<uint16_t>(18 + content.size()))
               .integer(uint32_t{1})
               .integer(static_cast<uint8_t>(trackables.size()))
               .out() +
           content;
  }

  std::string centroid(double x, double y, double z, int latency = 0) const {
    return module(0x02, begin()
                            .integer(static_cast<uint16_t>(latency))
                            .vector<double>(x, y, z)
                            .out());
  }
  std::string point(int index, double x, double y, double z,
                    int latency = 0) const {
    return module(0x06, begin()
                            .integer(static_cast<uint16_t>(latency))
                            .vector<double>(x, y, z)
                            .integer(static_cast<uint8_t>(index))
                            .out());
  }
  std::string quaternion(double x, double y, double z, double w) const {
    return module(
        0x03,
        begin().integer(uint16_t{0}).vector<double>(x, y, z).fraction(w).out());
  }
  std::string euler(int order, double a, double b, double c) const {
    return module(0x04, begin()
                            .integer(uint16_t{0})
                            .integer(static_cast<uint16_t>(order))
                            .vector<double>(a, b, c)
                            .out());
  }
  std::string motion(double x, double y, double z, double vx, double vy,
                     double vz) const {
    return module(0x20, begin()
                            .vector<double>(x, y, z)
                            .vector<float>(9, 9, 9)
                            .vector<float>(vx, vy, vz)
                            .out());
  }
  std::string pointMotion(int index, double x, double y, double z, double vx,
                          double vy, double vz) const {
    return module(0x21, begin()
                            .vector<double>(x, y, z)
                            .vector<float>(9, 9, 9)
                            .vector<float>(vx, vy, vz)
                            .integer(static_cast<uint8_t>(index))
                            .out());
  }
  std::string zones(const std::vector<std::string> &names) const {
    std::string content(1, static_cast<char>(names.size()));
    for (const auto &name : names) {
      content.push_back(static_cast<char>(name.size() + 2));
      content.push_back(static_cast<char>(name.size()));
      content += name;
    }
    return module(0x22, content);
  }

private:
  Writer(const Writer &as, std::string out)
      : _bigIntegers(as._bigIntegers), _bigFractions(as._bigFractions),
        _out(std::move(out)) {}
  template <typename T> Writer &put(T value, bool big) {
    auto raw = std::bit_cast<std::array<char, sizeof(T)>>(value);
    if (big != (std::endian::native == std::endian::big))
      std::ranges::reverse(raw);
    _out.append(raw.data(), raw.size());
    return *this;
  }

  bool _bigIntegers;
  bool _bigFractions;
  std::string _out;
};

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

void expectNear(const PhVector3f &a, const PhVector3f &b, float by = 1e-4f) {
  EXPECT_NEAR(a.x(), b.x(), by);
  EXPECT_NEAR(a.y(), b.y(), by);
  EXPECT_NEAR(a.z(), b.z(), by);
}

// ── The packets ────────────────────────────────────────────────────────────

TEST(PhRttrpm, ReadsAPacketAsTheProtocolSpellsIt) {
  ASSERT_EQ(kSpelled.size(), 67u);
  const auto packet = phRttrpmRead(kSpelled);
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->kind, PhRttrpmPacket::Kind::Motion);
  EXPECT_EQ(packet->id, 7u);
  ASSERT_EQ(packet->trackables.size(), 1u);
  const auto &anna = packet->trackables.front();
  EXPECT_EQ(anna.name, "Anna");
  EXPECT_FALSE(anna.frame);
  EXPECT_EQ(anna.latencyMs, 3);
  ASSERT_TRUE(anna.position);
  EXPECT_EQ(*anna.position, PhVector3d(1.5, -4.0, 2.0));
  EXPECT_FALSE(anna.rotation);
  EXPECT_EQ(anna.zones, std::vector<std::string>{"Riser"});
  // What the tests write is the same but for the frame's number.
  const Writer w;
  EXPECT_EQ(w.packet(7, {w.module(0x01, kSpelled.substr(21))}), kSpelled);
}

TEST(PhRttrpm, ReadsEveryModuleWhicheverWayRound) {
  for (const bool bigIntegers : {true, false})
    for (const bool bigFractions : {true, false}) {
      const Writer w(bigIntegers, bigFractions);
      const auto packet = phRttrpmRead(w.packet(
          0x01020304,
          {w.trackable("Anna", {w.quaternion(0, 0, 2, 2),
                                w.motion(1, 2, 3, 0.5, -0.25, 0),
                                w.point(2, 7, 8, 9, 5), w.point(1, 4, 5, 6),
                                w.pointMotion(1, 4, 5, 6, 1, 0, 0),
                                w.zones({"A", "", "Long name"})}),
           w.trackable("", {}), w.trackable("Bob", {w.centroid(-1, 0, 0)})}));
      ASSERT_TRUE(packet);
      EXPECT_EQ(packet->id, 0x01020304u);
      ASSERT_EQ(packet->trackables.size(), 3u);
      const auto &anna = packet->trackables[0];
      EXPECT_EQ(anna.frame, 99u);
      EXPECT_EQ(*anna.position, PhVector3d(1, 2, 3));
      EXPECT_EQ(*anna.velocity, PhVector3d(0.5, -0.25, 0));
      ASSERT_TRUE(anna.rotation);
      EXPECT_NEAR(anna.rotation->z(), std::sqrt(0.5), 1e-12);
      ASSERT_EQ(anna.points.size(), 2u);
      EXPECT_EQ(anna.points[0].index, 1);
      EXPECT_EQ(*anna.points[0].position, PhVector3d(4, 5, 6));
      EXPECT_EQ(*anna.points[0].velocity, PhVector3d(1, 0, 0));
      EXPECT_EQ(anna.points[1].latencyMs, 5);
      EXPECT_FALSE(anna.points[1].velocity);
      EXPECT_EQ(anna.zones, (std::vector<std::string>{"A", "", "Long name"}));
      EXPECT_EQ(packet->trackables[2].name, "Bob");
    }
}

TEST(PhRttrpm, StepsOverWhatItDoesNotKnow) {
  const Writer w;
  const auto packet = phRttrpmRead(
      w.packet(1, {w.module(0x77, "something"),
                   w.trackable("Anna", {w.module(0x78, ""), w.centroid(1, 2, 3),
                                        // zones as an older version wrote them
                                        w.module(0x22, "\x02\x01")})}));
  ASSERT_TRUE(packet);
  ASSERT_EQ(packet->trackables.size(), 1u);
  EXPECT_TRUE(packet->trackables[0].position);
  EXPECT_TRUE(packet->trackables[0].zones.empty());
  // A sign of life.
  const auto empty = phRttrpmRead(w.packet(2, {}));
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->trackables.empty());
  EXPECT_EQ(phRttrpmRead(w.packet(3, {}, 0x4434))->kind,
            PhRttrpmPacket::Kind::Lighting);
  EXPECT_EQ(phRttrpmRead(w.packet(3, {}, 0x4334, 1))->kind,
            PhRttrpmPacket::Kind::Foreign);
}

TEST(PhRttrpm, RefusesWhatIsCutShortOrIsNotIt) {
  const Writer w(false, false);
  const std::string whole = w.packet(
      1, {w.trackable("Anna", {w.centroid(1, 2, 3), w.euler(0x123, 1, 2, 3),
                               w.point(1, 1, 1, 1), w.zones({"A"})})});
  ASSERT_TRUE(phRttrpmRead(whole));
  for (size_t size = 0; size < whole.size(); ++size)
    EXPECT_FALSE(phRttrpmRead(whole.substr(0, size))) << size;
  EXPECT_FALSE(phRttrpmRead(std::string(100, 'x')));
  // A module that says it is less than its own header would never end.
  std::string endless = kSpelled;
  endless[20] = 0;
  EXPECT_FALSE(phRttrpmRead(endless));
  const double none = std::numeric_limits<double>::quiet_NaN();
  const auto nowhere = phRttrpmRead(
      w.packet(1, {w.trackable("Anna", {w.centroid(none, 0, 0),
                                        w.quaternion(0, 0, 0, 0)})}));
  ASSERT_TRUE(nowhere);
  EXPECT_FALSE(nowhere->trackables[0].position);
  EXPECT_FALSE(nowhere->trackables[0].rotation);

  // Whatever comes, it is read or it is not.
  std::mt19937 random(1);
  for (int i = 0; i < 20000; ++i) {
    std::string broken = i % 2 ? whole : kSpelled;
    for (int j = 0; j < 1 + i % 4; ++j)
      broken[random() % broken.size()] = static_cast<char>(random());
    (void)phRttrpmRead(broken.substr(0, 1 + random() % broken.size()));
    (void)phRttrpmRead(broken);
  }
}

TEST(PhRttrpm, TurnsGoOneAfterTheOther) {
  // A quarter about x, then about the y that this left: z goes to x, then on.
  const auto both = phRttrpmRotation(0x0123, kPi / 2, kPi / 2, 0);
  ASSERT_TRUE(both);
  const PhVector3d to = *both * PhVector3d(0, 0, 1);
  EXPECT_NEAR(to.x(), 1.0, 1e-12);
  const PhVector3d up = *both * PhVector3d(0, 1, 0);
  EXPECT_NEAR(up.z(), 1.0, 1e-12);
  // The order says about what: the same as the second and third number.
  const auto z = phRttrpmRotation(0x0312, kPi / 2, 0, 0);
  EXPECT_NEAR((*z * PhVector3d(1, 0, 0)).y(), 1.0, 1e-12);
  EXPECT_FALSE(phRttrpmRotation(0x0423, 0, 0, 0));
  EXPECT_FALSE(phRttrpmRotation(0, 0, 0, 0));
}

TEST(PhRttrpm, TheSendersAxesBecomeAScenes) {
  PhRttrpmSpace space;
  EXPECT_EQ(space.place({1, 2, 3}), PhVector3f(1, 3, 2));
  space.axes = PhRttrpmAxes::YUp;
  EXPECT_EQ(space.place({1, 2, 3}), PhVector3f(1, 2, 3));
  space.mirrorsDepth = true;
  space.scale = 0.001;
  expectNear(space.place({1000, 2000, 3000}), PhVector3f(1, 2, -3));

  // What is turned there and then moved here is where it is when it is moved
  // here and then turned.
  const auto turned = phRttrpmRotation(0x0123, 0.3, -1.1, 2.0);
  const PhVector3d ahead(0.2, 0.9, -0.4);
  for (const auto axes : {PhRttrpmAxes::ZUp, PhRttrpmAxes::YUp})
    for (const bool x : {false, true})
      for (const bool depth : {false, true}) {
        const PhRttrpmSpace each{axes, x, depth, 1.0};
        expectNear(each.turn(*turned) * each.place(ahead),
                   each.place(*turned * ahead));
      }
}

// ── Who is where ───────────────────────────────────────────────────────────

const Writer kWrite;

std::string annaAt(uint32_t id, double x, int latency = 0) {
  return kWrite.packet(
      id, {kWrite.trackable("Anna", {kWrite.centroid(x, 0, 0, latency)})});
}

TEST(PhRttrpmTracking, OnePacketAfterTheOther) {
  PhRttrpmTracking tracking;
  const auto from = endpoint("10.0.0.5");
  const auto x = [&] { return tracking.find("Anna")->position.x(); };
  EXPECT_TRUE(tracking.take(annaAt(5000, 1), from, kMs));
  EXPECT_EQ(tracking.updated(), std::vector<std::string>{"Anna"});
  // Twice, by two networks; and one that was overtaken.
  EXPECT_FALSE(tracking.take(annaAt(5000, 9), from, kMs));
  EXPECT_FALSE(tracking.take(annaAt(4999, 9), from, kMs));
  EXPECT_FLOAT_EQ(x(), 1.0f);
  EXPECT_TRUE(tracking.take(annaAt(5001, 2), from, 2 * kMs));
  // A system started again counts from the beginning, near or far.
  EXPECT_TRUE(tracking.take(annaAt(1, 3), from, 3 * kMs));
  EXPECT_FLOAT_EQ(x(), 3.0f);
  tracking.take(annaAt(500, 4), from, 4 * kMs);
  uint32_t id = 1;
  while (id < 100 && !tracking.take(annaAt(id, 5), from, 5 * kMs))
    ++id;
  EXPECT_LT(id, 30u);
  EXPECT_FLOAT_EQ(x(), 5.0f);
  // And round again after the last number there is.
  tracking.reset();
  EXPECT_TRUE(tracking.take(annaAt(0xFFFFFFFF, 1), from, kMs));
  EXPECT_TRUE(tracking.take(annaAt(0, 2), from, 2 * kMs));
}

TEST(PhRttrpmTracking, WhoIsNotSeenStaysWhereTheyWere) {
  PhRttrpmTracking tracking;
  const auto from = endpoint("10.0.0.5");
  EXPECT_TRUE(tracking.take(annaAt(1, 1, 4), from, 100 * kMs));
  // It was there before it was told.
  EXPECT_EQ(tracking.find("Anna")->timeNs, 96 * kMs);
  // Measured longer ago than can be said.
  tracking.take(annaAt(2, 7, 0xFFFF), from, 110 * kMs);
  EXPECT_FALSE(tracking.find("Anna")->tracked);
  EXPECT_FLOAT_EQ(tracking.find("Anna")->position.x(), 1.0f);
  EXPECT_TRUE(tracking.take(annaAt(3, 2), from, 120 * kMs));
  EXPECT_TRUE(tracking.find("Anna")->tracked);

  // Signs of life, and nobody in them.
  uint32_t id = 4;
  bool changed = false;
  int64_t now = 120 * kMs;
  const auto go = [&](int64_t until) {
    changed = false;
    for (; now < until; now += 10 * kMs) {
      EXPECT_FALSE(tracking.take(kWrite.packet(id++, {}), from, now));
      changed |= tracking.expire(now);
    }
    return changed;
  };
  EXPECT_FALSE(go(300 * kMs));
  EXPECT_TRUE(go(450 * kMs));
  EXPECT_FALSE(tracking.find("Anna")->tracked);
  EXPECT_TRUE(go(1300 * kMs));
  EXPECT_EQ(tracking.find("Anna"), nullptr);
  EXPECT_TRUE(tracking.isFollowing());
  tracking.expire(now + 1100 * kMs);
  EXPECT_FALSE(tracking.isFollowing());
}

TEST(PhRttrpmTracking, WithoutAPlaceOfItsOwnItIsAmongItsPoints) {
  PhRttrpmTracking tracking;
  const auto from = endpoint("10.0.0.5");
  tracking.take(
      kWrite.packet(
          1, {kWrite.trackable(
                 "Anna", {kWrite.point(1, 1, 0, 0), kWrite.point(2, 3, 2, 4),
                          kWrite.point(3, 9, 9, 9, 0xFFFF),
                          kWrite.pointMotion(1, 1, 0, 0, 2, 0, 0)})}),
      from, kMs);
  ASSERT_TRUE(tracking.find("Anna"));
  EXPECT_EQ(tracking.find("Anna")->position, PhVector3f(2, 2, 1));
  EXPECT_EQ(tracking.find("Anna")->velocity, PhVector3f(2, 0, 0));
  EXPECT_EQ(tracking.find("Anna:2")->position, PhVector3f(3, 4, 2));
  EXPECT_TRUE(tracking.find("Anna:1")->hasVelocity);
  EXPECT_FALSE(tracking.find("Anna:3")->tracked);
  EXPECT_EQ(tracking.trackables().size(), 1u);
  EXPECT_EQ(tracking.points().size(), 3u);
}

TEST(PhRttrpmTracking, ANameHasANumberOfItsOwn) {
  PhRttrpmTracking tracking;
  const auto from = endpoint("10.0.0.5");
  const auto of = [&](const std::string &name) {
    return kWrite.trackable(name, {kWrite.centroid(0, 0, 0)});
  };
  tracking.take(kWrite.packet(1, {of("Anna"), of("27"), of("Bob"), of("1")}),
                from, kMs);
  EXPECT_EQ(tracking.find("Anna")->id, 1);
  EXPECT_EQ(tracking.find("27")->id, 27);
  EXPECT_EQ(tracking.find("Bob")->id, 2);
  EXPECT_EQ(tracking.find("1")->id, 3); // that one was given away
  // Who comes back is who they were.
  tracking.expire(1500 * kMs);
  EXPECT_EQ(tracking.find("Bob"), nullptr);
  tracking.take(kWrite.packet(1, {of("Carl"), of("Bob")}), from, 1600 * kMs);
  EXPECT_EQ(tracking.find("Bob")->id, 2);
  EXPECT_EQ(tracking.find("Carl")->id, 4);
}

TEST(PhRttrpmTracking, FollowsOneOfSeveralSystems) {
  PhRttrpmTracking tracking;
  const auto one = endpoint("10.0.0.5"), two = endpoint("10.0.0.6");
  EXPECT_TRUE(tracking.take(annaAt(1, 1), one, kMs));
  EXPECT_FALSE(tracking.take(annaAt(1, 7), two, kMs));
  EXPECT_EQ(tracking.following(), "10.0.0.5");
  EXPECT_EQ(tracking.others(), "10.0.0.6");
  tracking.setServer("10.0.0.6");
  EXPECT_FALSE(tracking.take(annaAt(2, 1), one, kMs));
  EXPECT_TRUE(tracking.take(annaAt(2, 7), two, kMs));
  EXPECT_FLOAT_EQ(tracking.find("Anna")->position.x(), 7.0f);
  tracking.take(kWrite.packet(1, {}, 0x4434), endpoint("10.0.0.7"), kMs);
  EXPECT_EQ(tracking.lighting(), "10.0.0.7");
  EXPECT_EQ(tracking.others(), "10.0.0.5");
}

// ── The receiver ───────────────────────────────────────────────────────────

struct PhRttrpmReceiverTest : testing::Test {
  PhNetworkServer server;
  std::shared_ptr<PhRttrpmReceiverResource> receiver =
      std::make_shared<PhRttrpmReceiverResource>();
  PhUdpSocket socket;
  uint16_t port = 0;
  uint32_t id = 0;

  void SetUp() override {
    ASSERT_TRUE(server.initialize());
    port = freePort();
    receiver->setNetworkServer(&server);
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
  // Goes on sending until it is so.
  bool sending(const std::vector<std::string> &trackables,
               const std::function<bool()> &done) {
    return eventually([&] {
      send(kWrite.packet(++id, trackables));
      std::this_thread::sleep_for(5ms);
      return done();
    });
  }
};

TEST_F(PhRttrpmReceiverTest, AllItHearsIsOneSensorAndThoseListedOneEach) {
  receiver->setTrackers("Anna\n\n Lift:2 \nAnna\n");
  EXPECT_EQ(receiver->sensorNames(),
            (std::vector<std::string>{"Objects/Trackers", "Pose/Anna",
                                      "Pose/Lift:2"}));
  const auto anna = receiver->find<PhPoseSensor>("Anna");
  const auto point = receiver->find<PhPoseSensor>("Lift:2");
  // A quarter from x towards y, which is up here to the depth.
  const std::vector<std::string> both = {
      kWrite.trackable("Anna", {kWrite.centroid(1, 4, 1.7),
                                kWrite.motion(1, 4, 1.7, 0.5, 0, 0),
                                kWrite.euler(0x0123, 0, 0, kPi / 2)}),
      kWrite.trackable("Lift", {kWrite.centroid(-2, 6, 0.5),
                                kWrite.motion(-2, 6, 0.5, 0, 0, 0),
                                kWrite.point(2, -3, 6, 0.5)})};
  ASSERT_TRUE(sending(
      both, [&] { return anna->frameCount() > 0 && point->frameCount() > 0; }));
  EXPECT_EQ(anna->latest()->position, PhVector3f(1.0f, 1.7f, 4.0f));
  expectNear(anna->latest()->rotation * PhVector3f(1, 0, 0),
             PhVector3f(0, 0, 1));
  EXPECT_EQ(point->latest()->position, PhVector3f(-3.0f, 0.5f, 6.0f));

  const auto objects = receiver->find<PhObjectSensor>()->latest();
  ASSERT_EQ(objects->objects.size(), 2u);
  EXPECT_EQ(objects->objects[0].label, "Anna");
  EXPECT_EQ(objects->objects[0].position, PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_NEAR(objects->objects[0].yaw, -kPi / 2, 1e-4);
  EXPECT_EQ(objects->objects[0].motion, PhObjectMotion::Moving);
  EXPECT_EQ(objects->objects[1].motion, PhObjectMotion::Stopped);
  EXPECT_TRUE(sending(both, [&] { return receiver->isStreaming(); }));
  EXPECT_EQ(receiver->trackerOptions(), "Anna\nLift\nLift:2");

  // Told to be in other axes and another unit, it is so from the next on.
  receiver->setAxes(PhRttrpmAxes::YUp);
  receiver->setMirrorsX(true);
  receiver->setScale(0.5);
  EXPECT_TRUE(sending(both, [&] {
    return anna->latest()->position == PhVector3f(-0.5f, 2.0f, 0.85f);
  }));

  // A sensor still listed is the same one.
  receiver->setTrackers("Lift:2\nLift");
  EXPECT_EQ(receiver->find<PhPoseSensor>("Lift:2"), point);
  EXPECT_EQ(receiver->find<PhPoseSensor>("Anna"), nullptr);

  // And once nobody sends, nobody is there.
  EXPECT_TRUE(eventually([&] {
    return receiver->find<PhObjectSensor>()->latest()->objects.empty();
  }));
  EXPECT_TRUE(says("gone quiet"));
  EXPECT_TRUE(eventually([&] { return !receiver->isStreaming(); }));
}

TEST_F(PhRttrpmReceiverTest, SaysWhatIsWrong) {
  const std::vector<std::string> two = {
      kWrite.trackable("Anna", {kWrite.centroid(1, 0, 0)}),
      kWrite.trackable("5", {kWrite.centroid(2, 0, 0)})};
  const auto told = [&](const std::string &text) {
    return sending(two, [&] {
      return receiver->status().message.find(text) != std::string::npos;
    });
  };
  EXPECT_TRUE(eventually([&] {
    send(kWrite.packet(1, {}, 0x4434));
    return receiver->status().message.find("for lights") != std::string::npos;
  })) << receiver->status().message;
  EXPECT_TRUE(told("From 127.0.0.1")) << receiver->status().message;
  EXPECT_TRUE(told(": 5, Anna.")) << receiver->status().message;
  receiver->setTrackers("Bob");
  EXPECT_TRUE(told("No tracker 'Bob' is heard, only 5, Anna."))
      << receiver->status().message;
  EXPECT_EQ(receiver->status().severity, PhSeverity::Warning);
  receiver->setTrackers("");
  receiver->listHeard();
  receiver->listHeard();
  EXPECT_EQ(receiver->trackers(), "5\nAnna");
  receiver->setServer("10.9.9.9");
  EXPECT_TRUE(receiver->find<PhObjectSensor>()->latest()->objects.empty())
      << "another's trackers are not there any more";
  EXPECT_TRUE(told("'10.9.9.9' is not heard. There is 127.0.0.1"))
      << receiver->status().message;
  receiver->setGroup("10.0.0.1");
  EXPECT_TRUE(says("is not a multicast address")) << receiver->status().message;
}

TEST_F(PhRttrpmReceiverTest, ANodeOfASceneFollowsATracker) {
  receiver->setTrackers("Anna");
  PhNode3d world{"World"};
  PhNode3d *stage = world.createChild("Stage");
  stage->transform().setPosition(PhVector3f(10.0f, 0.0f, 0.0f));
  PhNode3d *node = stage->createChild("Singer");
  auto component = std::make_shared<PhTrackedPoseComponent3d>();
  node->addComponent(component);
  component->setDevice(PhRef<PhSensorSourceResource>(receiver));
  component->setSensor("Anna");
  world.loadNode();
  ASSERT_TRUE(
      sending({kWrite.trackable("Anna", {kWrite.centroid(1, 4, 1.7)})}, [&] {
        return receiver->find<PhPoseSensor>("Anna")->frameCount() > 0;
      }));
  component->updateNodeContent();
  const PhMatrix4f where = node->worldMatrix();
  EXPECT_NEAR(where(0, 3), 11.0f, 1e-5f);
  EXPECT_NEAR(where(1, 3), 1.7f, 1e-5f);
  EXPECT_NEAR(where(2, 3), 4.0f, 1e-5f);
  world.unloadNode();
}

TEST_F(PhRttrpmReceiverTest, AGraphHearsOfComingAndGoingAndOfZones) {
  auto graph = std::make_shared<PhGraph>();
  auto node = std::make_shared<PhRttrpmTrackerNode>();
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
  const auto text = [&](const char *pin) {
    return node->findOutput(pin)->value().toString();
  };
  const auto annaIn = [&](const std::vector<std::string> &zones) {
    return std::vector<std::string>{kWrite.trackable(
        "Anna", {kWrite.motion(1, 4, 1.7, 0.5, 0, 0), kWrite.zones(zones)})};
  };
  const auto found = fired("found"), lost = fired("lost");
  auto entered = fired("entered"), left = fired("left");
  node->process();
  EXPECT_FALSE(node->findOutput("tracked")->value().toBool());
  EXPECT_EQ(fired("found"), found);

  // Into two at once: one a step.
  std::vector<std::string> into;
  ASSERT_TRUE(sending(annaIn({"Riser", "Pit"}), [&] {
    node->process();
    if (fired("entered") != entered) {
      entered = fired("entered");
      into.push_back(text("zone"));
    }
    return into.size() == 2;
  }));
  EXPECT_EQ(into, (std::vector<std::string>{"Riser", "Pit"}));
  EXPECT_NE(fired("found"), found);
  EXPECT_EQ(read("position"), PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_EQ(read("velocity"), PhVector3f(0.5f, 0, 0));
  EXPECT_EQ(text("zones"), "Riser, Pit");
  EXPECT_EQ(fired("left"), left);
  ASSERT_TRUE(sending(annaIn({"Pit"}), [&] {
    node->process();
    return fired("left") != left;
  }));
  EXPECT_EQ(text("zone"), "Riser");
  EXPECT_EQ(text("zones"), "Pit");
  EXPECT_EQ(fired("entered"), entered);

  // Lost, it stays where it was, stands still, and is in no zone.
  left = fired("left");
  ASSERT_TRUE(sending({}, [&] {
    node->process();
    return fired("lost") != lost;
  }));
  EXPECT_NE(fired("left"), left);
  EXPECT_EQ(text("zones"), "");
  EXPECT_EQ(read("position"), PhVector3f(1.0f, 1.7f, 4.0f));
  EXPECT_EQ(read("velocity"), PhVector3f::Zero());
  node->stopNode();
}

TEST(PhRttrpmResources, TheirSettingsAreSaved) {
  PhRttrpmReceiverResource receiver;
  EXPECT_EQ(receiver.port(), 24002);
  receiver.setGroup("239.1.2.3");
  receiver.setPort(5000);
  receiver.setLocalAddress("10.0.0.2");
  receiver.setServer("10.0.0.9");
  receiver.setTrackers("Anna\n7");
  receiver.setAxes(PhRttrpmAxes::YUp);
  receiver.setMirrorsX(true);
  receiver.setMirrorsDepth(true);
  receiver.setScale(0.001);
  PhRttrpmReceiverResource read;
  auto *type = PhTypeRegistry::getType<PhRttrpmReceiverResource>();
  PhReflectionArchive::load(&read, type,
                            PhReflectionArchive::save(&receiver, type));
  EXPECT_EQ(read.group(), "239.1.2.3");
  EXPECT_EQ(read.port(), 5000);
  EXPECT_EQ(read.localAddress(), "10.0.0.2");
  EXPECT_EQ(read.server(), "10.0.0.9");
  EXPECT_EQ(read.trackers(), "Anna\n7");
  EXPECT_EQ(read.axes(), PhRttrpmAxes::YUp);
  EXPECT_TRUE(read.mirrorsX());
  EXPECT_TRUE(read.mirrorsDepth());
  EXPECT_DOUBLE_EQ(read.scale(), 0.001);
  EXPECT_NE(read.find<PhPoseSensor>("Anna"), nullptr);
}

} // namespace
