#include <graph/PhGraphPort.hpp>
#include <ml/PhTensor.hpp>
#include <network/PhArtNet.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <resource/device/PhArtNetTimecodeResource.hpp>
#include "PhDmxInputResource.hpp"
#include "PhDmxMerger.hpp"
#include "PhDmxOutputResource.hpp"
#include "PhDmxPackets.hpp"
#include "PhDmxReceiveNode.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// No console is needed: packets are written byte by byte from the standards,
// and a device hears them on the loopback.
namespace {

using namespace std::chrono_literals;
using namespace std::string_literals;
using Clock = PhDmxMerger::Clock;

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds timeout = 5s) {
  const auto end = Clock::now() + timeout;
  while (!is()) {
    if (Clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

// E1.31's Table 4-1, with three channels.
std::string sacn(const std::string &levels = "\x0A\x14\x1E"s) {
  const auto length = [&](size_t after) {
    const size_t n = 0x7000 | (after + levels.size());
    return std::string{static_cast<char>(n >> 8), static_cast<char>(n)};
  };
  const std::string name = "Console";
  const size_t count = levels.size() + 1;
  return "\x00\x10\x00\x00"
         "ASC-E1.17\x00\x00\x00"s +
         length(110) +
         "\x00\x00\x00\x04"
         "0123456789abcdef"s +
         length(88) + "\x00\x00\x00\x02"s + name +
         std::string(64 - name.size(), '\0') + "\x78" + // priority 120
         "\x00\x00"s +                                  // not synchronized
         "\x05" + "\x00"s +                             // sequence, options
         "\x01\x02" +                                   // universe 258
         length(11) + "\x02\xA1\x00\x00\x00\x01"s +
         std::string{static_cast<char>(count >> 8), static_cast<char>(count)} +
         "\x00"s + levels;
}

std::string with(std::string packet, size_t at, int byte) {
  packet.at(at) = static_cast<char>(byte);
  return packet;
}

PhDmxPacket from(const std::string &source, std::vector<uint8_t> levels,
                 int priority = 100, int sequence = -1) {
  PhDmxPacket packet;
  packet.source = packet.name = source;
  packet.priority = priority;
  packet.sequence = sequence;
  packet.count = static_cast<int>(levels.size());
  std::copy(levels.begin(), levels.end(), packet.levels.begin());
  return packet;
}

PhDmxUniverse universeOf(std::vector<uint8_t> levels) {
  PhDmxUniverse universe{};
  std::copy(levels.begin(), levels.end(), universe.begin());
  return universe;
}

struct DmxInputFixture : ::testing::Test {
  PhNetworkServer network;
  std::shared_ptr<PhDmxInputResource> input =
      std::make_shared<PhDmxInputResource>();
  PhUdpSocket console;
  uint16_t port = 0;

  void SetUp() override {
    ASSERT_TRUE(network.initialize());
    PhUdpSocket free;
    ASSERT_TRUE(free.bind(PhEndpoint(PhIpAddress::any(), 0)));
    port = free.localEndpoint().port();
    ASSERT_TRUE(console.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
    console.setMulticastInterface(PhIpAddress::loopback());
    input->setNetworkServer(&network);
    input->setPort(port);
    input->setLocalAddress("127.0.0.1");
  }
  void TearDown() override {
    while (input->isEnabled())
      input->disable();
    input.reset();
    network.finalize();
  }

  std::string said() const { return input->status().message; }
  void listen() {
    input->enable();
    ASSERT_TRUE(eventually([&] {
      return said().find("nothing heard yet") != std::string::npos;
    })) << said();
  }
  void send(const std::string &packet,
            PhIpAddress to = PhIpAddress::loopback()) {
    ASSERT_GT(
        console.sendTo(packet.data(), packet.size(), PhEndpoint(to, port)), 0);
  }
  bool reads(int universe, int address, int level) {
    return eventually([&] {
      return std::lround(input->channel(universe, address) * 255.0f) == level &&
             !std::isnan(input->channel(universe, address));
    });
  }
};

} // namespace

// ── Packets ────────────────────────────────────────────────────────────────

TEST(PhDmxRead, SacnAsTheStandardWritesIt) {
  const auto packet = phSacnRead(sacn());
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->source, "0123456789abcdef");
  EXPECT_EQ(packet->name, "Console");
  EXPECT_EQ(packet->universe, 258);
  EXPECT_EQ(packet->priority, 120);
  EXPECT_EQ(packet->sequence, 5);
  EXPECT_EQ(packet->count, 3);
  EXPECT_FALSE(packet->last);
  EXPECT_EQ(packet->levels, universeOf({10, 20, 30}));
  EXPECT_TRUE(phSacnRead(with(sacn(), 112, 0x40))->last);

  EXPECT_FALSE(phSacnRead(with(sacn(), 112, 0x80))) << "a preview";
  EXPECT_FALSE(phSacnRead(with(sacn(), 125, 0xDD))) << "another start code";
  EXPECT_FALSE(phSacnRead(with(sacn(), 21, 0x08))) << "a list of universes";
  EXPECT_FALSE(phSacnRead(with(sacn(), 124, 9))) << "more than there is";
  for (size_t size = 0; size < sacn().size(); ++size)
    EXPECT_FALSE(phSacnRead(sacn().substr(0, size))) << size;
}

TEST(PhDmxRead, ArtDmxAsTheStandardWritesIt) {
  const std::string bytes =
      "Art-Net\x00\x00\x50\x00\x0E\x07\x00\x34\x12\x00\x04\x01\x02\x03\xFF"s;
  const auto packet = phArtDmxRead(bytes);
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->universe, 0x1234);
  EXPECT_EQ(packet->sequence, 7);
  EXPECT_EQ(packet->count, 4);
  EXPECT_EQ(packet->levels, universeOf({1, 2, 3, 255}));
  EXPECT_EQ(phArtDmxRead(with(bytes, 12, 0))->sequence, -1);
  EXPECT_FALSE(phArtDmxRead(with(bytes, 9, 0x51)));
  for (size_t size = 0; size < bytes.size(); ++size)
    EXPECT_FALSE(phArtDmxRead(bytes.substr(0, size))) << size;
}

TEST(PhDmxRead, WhatIsWrittenIsReadBack) {
  PhDmxUniverse levels{};
  for (size_t i = 0; i < levels.size(); ++i)
    levels[i] = static_cast<uint8_t>(i * 7);
  PhSacnSource source;
  source.id[3] = 9;
  source.name = "照明";
  source.priority = 7;
  const auto s = phSacnRead(phSacnDataPacket(source, 63999, 200, levels));
  ASSERT_TRUE(s);
  EXPECT_EQ(s->levels, levels);
  EXPECT_EQ(s->name, source.name);
  EXPECT_EQ(s->priority, 7);
  EXPECT_EQ(s->universe, 63999);
  const auto a = phArtDmxRead(phArtDmxPacket(32767, 200, levels));
  ASSERT_TRUE(a);
  EXPECT_EQ(a->levels, levels);
  EXPECT_EQ(a->universe, 32767);
}

TEST(PhDmxRead, APollIsAnsweredWithTheUniverses) {
  EXPECT_TRUE(phIsArtPoll("Art-Net\x00\x00\x20\x00\x0E\x02\x00"s));
  EXPECT_FALSE(phIsArtPoll("Art-Net\x00\x00\x50\x00\x0E\x02\x00"s));
  const auto replies =
      phArtPollReplyPackets(*PhIpAddress::fromString("10.1.2.3"), "照明の入力",
                            {0, 1, 2, 3, 4, 0x1234});
  ASSERT_EQ(replies.size(), 3u);
  const auto byte = [&](size_t reply, size_t at) {
    return static_cast<int>(static_cast<uint8_t>(replies[reply].at(at)));
  };
  for (const auto &reply : replies) {
    EXPECT_EQ(reply.size(), 239u);
    EXPECT_EQ(reply.substr(0, 16),
              "Art-Net\x00\x00\x21\x0A\x01\x02\x03\x36\x19"s);
    EXPECT_EQ(reply.substr(207, 4), "\x0A\x01\x02\x03"s);
  }
  EXPECT_EQ(std::string(replies[0].c_str() + 26), "照明の入力");
  EXPECT_EQ(byte(0, 173), 4);
  EXPECT_EQ(replies[0].substr(174, 4), "\x80\x80\x80\x80"s);
  EXPECT_EQ(replies[0].substr(190, 4), "\x00\x01\x02\x03"s);
  EXPECT_EQ(byte(1, 173), 1);
  EXPECT_EQ(byte(1, 190), 4);
  EXPECT_EQ(byte(2, 18), 0x12);
  EXPECT_EQ(byte(2, 19), 0x3);
  EXPECT_EQ(byte(2, 190), 0x4);
  EXPECT_EQ(byte(2, 211), 3);
}

TEST(PhDmxRead, UniversesAreWrittenAsRanges) {
  std::string why;
  const auto read = [&](const char *text,
                        PhDmxProtocol protocol = PhDmxProtocol::Sacn) {
    why.clear();
    return phDmxReadUniverses(text, protocol, why);
  };
  EXPECT_EQ(read("1-4, 7"), (std::vector<int>{1, 2, 3, 4, 7}));
  EXPECT_EQ(read(" 7 ,3 - 4,,4"), (std::vector<int>{3, 4, 7}));
  EXPECT_EQ(why, "");
  EXPECT_EQ(read("0", PhDmxProtocol::ArtNet), std::vector<int>{0});
  for (const char *bad : {"", "0", "x", "1-", "-1", "4-1", "1 2", "64000",
                          "1-600", "99999999999"}) {
    EXPECT_TRUE(read(bad).empty()) << bad;
    EXPECT_NE(why, "") << bad;
  }
}

// ── Several sources ────────────────────────────────────────────────────────

TEST(PhDmxMerger, TheHighestPriorityThenTheHighestLevel) {
  PhDmxMerger merger;
  const auto now = Clock::now();
  EXPECT_FALSE(merger.isLive());
  merger.take(from("a", {10, 200}), now);
  merger.take(from("b", {50, 100}), now);
  EXPECT_EQ(merger.levels(), universeOf({50, 200}));
  EXPECT_EQ(merger.names(), (std::vector<std::string>{"a", "b"}));
  merger.take(from("backup", {1, 1}, 90), now);
  EXPECT_EQ(merger.levels(), universeOf({50, 200}));
  merger.take(from("main", {2, 2}, 150), now + 2s);
  EXPECT_EQ(merger.levels(), universeOf({2, 2}));
  // It says that it ends; and the others go silent.
  auto last = from("main", {}, 150);
  last.last = true;
  EXPECT_TRUE(merger.take(last, now + 2s));
  EXPECT_EQ(merger.levels(), universeOf({50, 200}));
  merger.take(from("b", {50, 100}), now + 2s);
  EXPECT_TRUE(merger.expire(now + 3s, 2500ms));
  EXPECT_EQ(merger.levels(), universeOf({50, 100}));
  EXPECT_FALSE(merger.expire(now + 3s, 2500ms));
  EXPECT_TRUE(merger.expire(now + 5s, 2500ms));
  EXPECT_FALSE(merger.isLive());
  EXPECT_EQ(merger.levels(), universeOf({50, 100})) << "as it was left";
}

TEST(PhDmxMerger, OneThatWasOvertakenIsLeftOut) {
  PhDmxMerger merger;
  const auto now = Clock::now();
  const auto level = [&](uint8_t level, int sequence) {
    merger.take(from("a", {level}, 100, sequence), now);
    return static_cast<int>(merger.levels()[0]);
  };
  EXPECT_EQ(level(1, 254), 1);
  EXPECT_EQ(level(2, 1), 2); // round
  EXPECT_EQ(level(3, 255), 2);
  EXPECT_EQ(level(4, 1), 2);
  EXPECT_EQ(level(5, 2), 5);
  EXPECT_EQ(level(6, 200), 6); // started over
}

// ── The device ─────────────────────────────────────────────────────────────

TEST_F(DmxInputFixture, HearsAUniverseThatIsMulticast) {
  input->setUniverses("1, 258");
  EXPECT_EQ(input->sensorNames(),
            (std::vector<std::string>{"Dmx/Universe 1", "Dmx/Universe 258"}));
  EXPECT_TRUE(std::isnan(input->channel(258, 1)));
  listen();
  send(sacn(), phSacnMulticastAddress(258));
  EXPECT_TRUE(reads(258, 3, 30)) << said();
  EXPECT_TRUE(std::isnan(input->channel(1, 1)));
  EXPECT_TRUE(std::isnan(input->channel(2, 1)));
  EXPECT_TRUE(std::isnan(input->channel(258, 513)));
  EXPECT_TRUE(eventually([&] {
    return said() == "Receiving 1 of 2 universes from Console.";
  })) << said();
  // Said a moment after its status.
  EXPECT_TRUE(eventually([&] { return input->isStreaming(); }));
  // Unicast is heard as well.
  send(with(sacn("\x63"s), 111, 6));
  EXPECT_TRUE(reads(258, 1, 99));
}

TEST_F(DmxInputFixture, AUniverseThatEndsIsHeldOrGoesDark) {
  input->setUniverses("258");
  listen();
  send(sacn());
  ASSERT_TRUE(reads(258, 1, 10));
  send(with(with(sacn(), 112, 0x40), 111, 6));
  const auto sensor = input->find<PhDmxSensor>();
  ASSERT_TRUE(eventually([&] { return !sensor->latest()->live; }));
  EXPECT_TRUE(reads(258, 1, 10));
  EXPECT_TRUE(eventually([&] {
    return said().find("no longer sent: held") != std::string::npos;
  })) << said();
  input->setHoldLast(false);
  EXPECT_TRUE(reads(258, 1, 0));
  // Silence is an end too.
  send(with(sacn(), 111, 7));
  ASSERT_TRUE(reads(258, 1, 10));
  const auto start = Clock::now();
  EXPECT_TRUE(reads(258, 1, 0));
  EXPECT_GT(Clock::now() - start, 2s);
}

TEST_F(DmxInputFixture, HearsArtNetAndAnswersAPoll) {
  input->setProtocol(PhDmxProtocol::ArtNet);
  input->setUniverses("0-5");
  listen();
  send(phArtDmxPacket(5, 1, universeOf({7, 8})));
  EXPECT_TRUE(reads(5, 2, 8)) << said();
  EXPECT_TRUE(eventually(
      [&] { return said().find("from 127.0.0.1") != std::string::npos; }));
  send("Art-Net\x00\x00\x20\x00\x0E\x02\x00"s);
  for (int i = 0; i < 2; ++i) {
    ASSERT_TRUE(console.waitReadable(2s));
    char buffer[512];
    PhEndpoint who;
    EXPECT_EQ(console.receiveFrom(buffer, sizeof(buffer), who), 239);
    EXPECT_EQ(std::string(buffer + 10, 4), "\x7F\x00\x00\x01"s);
  }
}

TEST_F(DmxInputFixture, ArtNetTimecodeSharesItsPort) {
  auto timecode = std::make_shared<PhArtNetTimecodeResource>();
  timecode->setNetworkServer(&network);
  timecode->setPort(port);
  timecode->enable();
  input->setProtocol(PhDmxProtocol::ArtNet);
  input->setUniverses("0");
  listen();
  ASSERT_TRUE(eventually([&] {
    return timecode->status().message.find("no timecode yet") !=
           std::string::npos;
  }));
  send(phArtNetTimecodePacket(PhTimecode(1, 2, 3, 4, PhFrameRate::Fps_25)));
  send(phArtDmxPacket(0, 1, universeOf({9})));
  EXPECT_TRUE(reads(0, 1, 9));
  EXPECT_TRUE(
      eventually([&] { return timecode->timecode() == "01:02:03:04"; }));
  input->disable(); // the other goes on
  send(phArtNetTimecodePacket(PhTimecode(1, 2, 3, 5, PhFrameRate::Fps_25)));
  EXPECT_TRUE(
      eventually([&] { return timecode->timecode() == "01:02:03:05"; }));
  timecode->disable();
}

// What this program sends, another one hears: more universes than Linux lets a
// socket have.
TEST_F(DmxInputFixture, HearsADmxOutput) {
  input->setUniverses("1-40");
  listen();
  auto output = std::make_shared<PhDmxOutputResource>();
  output->setName("Rig");
  output->setLocalAddress("127.0.0.1");
  output->setPort(port);
  output->setFixtures("");
  for (int universe = 1; universe <= 40; ++universe)
    output->setChannel(universe, universe, 1.0f);
  output->enable();
  for (int universe = 1; universe <= 40; ++universe)
    EXPECT_TRUE(reads(universe, universe, 255)) << universe << ": " << said();
  EXPECT_TRUE(eventually([&] {
    return said() == "Receiving 40 of 40 universes from Phantom Studio - Rig.";
  })) << said();
  output->disable();
  EXPECT_TRUE(eventually([&] { return !input->isStreaming(); }))
      << "it says that it ends";
}

TEST_F(DmxInputFixture, ItSaysWhatIsWrong) {
  input->setUniverses("1-x");
  input->enable();
  EXPECT_TRUE(eventually(
      [&] { return said().find("is no universe") != std::string::npos; }));
  EXPECT_TRUE(input->sensors().empty());
  input->setUniverses("1");
  input->setLocalAddress("203.0.113.7"); // nobody's
  EXPECT_TRUE(eventually([&] {
    return said().find("network of 203.0.113.7") != std::string::npos;
  })) << said();
  input->setLocalAddress("console");
  EXPECT_TRUE(eventually(
      [&] { return said().find("not an IPv4") != std::string::npos; }));
  input->setLocalAddress("127.0.0.1");
  EXPECT_TRUE(eventually([&] {
    return said().find("nothing heard yet") != std::string::npos;
  })) << said();
}

// ── The node ───────────────────────────────────────────────────────────────

TEST_F(DmxInputFixture, TheNodeReadsValuesAndRunsOn) {
  input->setProtocol(PhDmxProtocol::ArtNet);
  input->setUniverses("0-3");
  PhDmxReceiveNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(input));
  node.setSensor("Universe 1");
  node.setAddress(511);
  node.startNode();
  uint64_t seen = node.findOutput("changed")->revision();
  const auto changed = [&] {
    node.process();
    const uint64_t revision = node.findOutput("changed")->revision();
    return std::exchange(seen, revision) != revision;
  };
  EXPECT_FALSE(changed());
  EXPECT_EQ(node.findOutput("value")->value().toFloat(), 0.0f);
  EXPECT_FALSE(node.findOutput("live")->value().toBool());

  listen();
  PhDmxUniverse one{};
  one[510] = 0x80;
  one[511] = 0x01;
  send(phArtDmxPacket(1, 1, one));
  send(phArtDmxPacket(2, 1, universeOf({255, 255, 51})));
  ASSERT_TRUE(reads(2, 3, 51));
  EXPECT_TRUE(changed());
  EXPECT_FALSE(changed());
  EXPECT_TRUE(node.findOutput("live")->value().toBool());
  EXPECT_FLOAT_EQ(node.findOutput("value")->value().toFloat(), 128.0f / 255.0f);

  const auto values = [&] {
    node.process();
    const auto tensor = node.findOutput("values")->value().getAs<PhTensor>();
    return std::vector<float>(tensor->floatData(),
                              tensor->floatData() + tensor->elementCount());
  };
  node.setCount(5);
  EXPECT_EQ(values(), (std::vector<float>{128 / 255.0f, 1 / 255.0f, 1.0f, 1.0f,
                                          51 / 255.0f}));
  node.setFine(true);
  node.setCount(2);
  EXPECT_EQ(values(), (std::vector<float>{0x8001 / 65535.0f, 1.0f}));
  node.setChannelsPerUniverse(510); // the address is past it: the next's
  EXPECT_EQ(values(), (std::vector<float>{1.0f, 0x3300 / 65535.0f}));
  node.setCount(2000); // past the last universe
  EXPECT_EQ(values().size(), 2000u);
  node.stopNode();
}
