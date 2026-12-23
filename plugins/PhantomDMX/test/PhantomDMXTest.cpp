#include <core/PhImage.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphPort.hpp>
#include <ml/PhTensor.hpp>
#include <network/PhUdpSocket.hpp>
#include "PhDmxFixtures.hpp"
#include "PhDmxOutputResource.hpp"
#include "PhDmxPackets.hpp"
#include "PhDmxSendNode.hpp"
#include "PhDmxTransmitter.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// No light is needed: packets are held against the standards byte by byte, and
// a device's are received on the loopback.
namespace {

using namespace std::chrono_literals;
using Clock = PhDmxTransmitter::Clock;

int byteAt(const std::string &packet, size_t at) {
  return static_cast<uint8_t>(packet.at(at));
}
int wordAt(const std::string &packet, size_t at) {
  return byteAt(packet, at) << 8 | byteAt(packet, at + 1);
}

// An sACN data packet as a receiver reads it.
struct Heard {
  int universe = 0;
  int sequence = 0;
  int priority = 0;
  bool last = false;
  std::string source;
  std::vector<int> levels; // [1] is channel 1
};
std::optional<Heard> parsed(const std::string &packet) {
  if (packet.size() != 638)
    return std::nullopt;
  Heard h;
  h.source = packet.c_str() + 44;
  h.priority = byteAt(packet, 108);
  h.sequence = byteAt(packet, 111);
  h.last = byteAt(packet, 112) & 0x40;
  h.universe = wordAt(packet, 113);
  for (size_t i = 0; i <= 512; ++i)
    h.levels.push_back(byteAt(packet, 125 + i));
  return h;
}

// A lighting node on the loopback.
class Receiver {
public:
  Receiver() {
    _socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    _socket.setBlocking(false);
  }
  int port() const { return _socket.localEndpoint().port(); }

  std::optional<Heard> next(std::chrono::milliseconds timeout) {
    if (!_socket.waitReadable(timeout))
      return std::nullopt;
    char buffer[2048];
    PhEndpoint from;
    const long n = _socket.receiveFrom(buffer, sizeof(buffer), from);
    return n > 0 ? parsed(std::string(buffer, static_cast<size_t>(n)))
                 : std::nullopt;
  }
  // The first that is what is asked for, within two seconds.
  std::optional<Heard> until(const std::function<bool(const Heard &)> &is) {
    const auto end = Clock::now() + 2s;
    while (Clock::now() < end)
      if (auto heard = next(50ms); heard && is(*heard))
        return heard;
    return std::nullopt;
  }

private:
  PhUdpSocket _socket;
};

std::shared_ptr<PhDmxOutputResource> outputTo(const Receiver &receiver,
                                              const std::string &fixtures) {
  auto output = std::make_shared<PhDmxOutputResource>();
  output->setName("Rig");
  output->setHost("127.0.0.1");
  output->setPort(receiver.port());
  output->setFixtures(fixtures);
  return output;
}

} // namespace

// ── Packets ────────────────────────────────────────────────────────────────

TEST(PhDmxPackets, ArtDmxIsAsWritten) {
  PhDmxUniverse levels{};
  levels[0] = 1;
  levels[511] = 255;
  const std::string packet = phArtDmxPacket(0x1234, 7, levels);
  ASSERT_EQ(packet.size(), 18u + 512u);
  EXPECT_EQ(packet.substr(0, 8), std::string("Art-Net\0", 8));
  EXPECT_EQ(byteAt(packet, 8), 0x00); // OpDmx, low byte first
  EXPECT_EQ(byteAt(packet, 9), 0x50);
  EXPECT_EQ(wordAt(packet, 10), 14);
  EXPECT_EQ(byteAt(packet, 12), 7);
  EXPECT_EQ(byteAt(packet, 14), 0x34); // sub-net and universe
  EXPECT_EQ(byteAt(packet, 15), 0x12); // net
  EXPECT_EQ(wordAt(packet, 16), 512);
  EXPECT_EQ(byteAt(packet, 18), 1);
  EXPECT_EQ(byteAt(packet, 529), 255);
}

// The offsets and values of E1.31-2018, table 4-1.
TEST(PhDmxPackets, SacnDataIsAsWritten) {
  PhSacnSource source;
  source.id.fill(0xAB);
  source.name = "Stage";
  source.priority = 150;
  PhDmxUniverse levels{};
  levels[0] = 9;
  levels[511] = 200;
  const std::string packet = phSacnDataPacket(source, 7962, 42, levels);
  ASSERT_EQ(packet.size(), 638u);
  EXPECT_EQ(wordAt(packet, 0), 0x0010);
  EXPECT_EQ(wordAt(packet, 2), 0);
  EXPECT_EQ(packet.substr(4, 12), std::string("ASC-E1.17\0\0\0", 12));
  EXPECT_EQ(wordAt(packet, 16), 0x726e);
  EXPECT_EQ(wordAt(packet, 20), 4);
  EXPECT_EQ(byteAt(packet, 22), 0xAB);
  EXPECT_EQ(byteAt(packet, 37), 0xAB);
  EXPECT_EQ(wordAt(packet, 38), 0x7258);
  EXPECT_EQ(wordAt(packet, 42), 2);
  EXPECT_STREQ(packet.c_str() + 44, "Stage");
  EXPECT_EQ(byteAt(packet, 108), 150);
  EXPECT_EQ(byteAt(packet, 111), 42);
  EXPECT_EQ(byteAt(packet, 112), 0);
  EXPECT_EQ(wordAt(packet, 113), 7962);
  EXPECT_EQ(wordAt(packet, 115), 0x720b);
  EXPECT_EQ(byteAt(packet, 117), 0x02);
  EXPECT_EQ(byteAt(packet, 118), 0xa1);
  EXPECT_EQ(wordAt(packet, 119), 0);
  EXPECT_EQ(wordAt(packet, 121), 1);
  EXPECT_EQ(wordAt(packet, 123), 0x0201);
  EXPECT_EQ(byteAt(packet, 125), 0);
  EXPECT_EQ(byteAt(packet, 126), 9);
  EXPECT_EQ(byteAt(packet, 637), 200);
  EXPECT_EQ(byteAt(phSacnDataPacket(source, 1, 0, levels, true), 112), 0x40);
  EXPECT_EQ(phSacnMulticastAddress(7962).toString(), "239.255.31.26");
}

TEST(PhDmxPackets, ALongNameIsCutBetweenCharacters) {
  PhSacnSource source;
  for (int i = 0; i < 30; ++i)
    source.name += "灯"; // three bytes each: 63 is 21 of them
  source.name.insert(0, "a");
  const std::string packet = phSacnDataPacket(source, 1, 0, {});
  EXPECT_EQ(std::string(packet.c_str() + 44).size(), 61u);
}

TEST(PhDmxPackets, DiscoveryListsTheUniverses) {
  std::vector<int> universes;
  for (int i = 600; i > 0; --i)
    universes.push_back(i);
  const auto pages = phSacnDiscoveryPackets({}, universes);
  ASSERT_EQ(pages.size(), 2u);
  EXPECT_EQ(pages[0].size(), 120u + 2 * 512);
  EXPECT_EQ(wordAt(pages[0], 20), 8);
  EXPECT_EQ(wordAt(pages[0], 42), 2);
  EXPECT_EQ(wordAt(pages[0], 116), 1);
  EXPECT_EQ(wordAt(pages[0], 112), 0x7000 | (8 + 2 * 512));
  EXPECT_EQ(byteAt(pages[1], 118), 1); // page
  EXPECT_EQ(byteAt(pages[1], 119), 1); // the last
  EXPECT_EQ(wordAt(pages[0], 120), 1);
  EXPECT_EQ(wordAt(pages[1], 120), 513);
}

// ── The list ───────────────────────────────────────────────────────────────

TEST(PhDmxFixtures, AListIsRead) {
  std::vector<std::string> problems;
  const auto list =
      phDmxParseFixtures("# the front\n"
                         "1.1 Spot #1: Dimmer Pan:16=0.5 _ Shutter=1  # left\n"
                         "\r\n"
                         "1.101  Par x3: Dimmer Red Green Blue\r\n"
                         "0.512 霧: Fog:switch\n",
                         &problems);
  EXPECT_TRUE(problems.empty()) << problems.front();
  ASSERT_EQ(list.size(), 5u);
  EXPECT_EQ(list[0].name, "Spot #1");
  EXPECT_EQ(list[0].footprint, 5);
  ASSERT_EQ(list[0].channels.size(), 3u);
  EXPECT_EQ(list[0].channels[1].bytes, (std::vector<int>{1, 2}));
  EXPECT_DOUBLE_EQ(list[0].channels[1].idle, 0.5);
  EXPECT_EQ(list[0].channels[2].name, "Shutter");
  EXPECT_EQ(list[0].channels[2].bytes, std::vector<int>{4});
  EXPECT_EQ(list[1].name, "Par 1");
  EXPECT_EQ(list[3].name, "Par 3");
  EXPECT_EQ(list[3].address, 109);
  EXPECT_EQ(list[4].universe, 0);
  EXPECT_EQ(list[4].address, 512);
  EXPECT_TRUE(list[4].channels[0].isSwitch);
}

TEST(PhDmxFixtures, WhatIsWrongIsSaidAndLeftOut) {
  const auto problemOf = [](const std::string &text) {
    std::vector<std::string> problems;
    phDmxParseFixtures(text, &problems);
    return problems.size() == 1 ? problems.front()
                                : std::to_string(problems.size());
  };
  EXPECT_NE(problemOf("1 Spot: Dimmer").find("line 1: '1' is not"),
            std::string::npos);
  EXPECT_NE(problemOf("1.513 Spot: Dimmer").find("is not"), std::string::npos);
  EXPECT_NE(problemOf("1.1 Spot Dimmer").find("no ':'"), std::string::npos);
  EXPECT_NE(problemOf("1.1 : Dimmer").find("no name"), std::string::npos);
  EXPECT_NE(problemOf("1.1 Spot:").find("no channels"), std::string::npos);
  EXPECT_NE(problemOf("1.1 Spot: Pan:8").find("16 or switch"),
            std::string::npos);
  EXPECT_NE(problemOf("1.1 Spot: Pan=2").find("0 to 1"), std::string::npos);
  EXPECT_NE(problemOf("1.1 Spot: Pan=nan").find("0 to 1"), std::string::npos);
  EXPECT_NE(problemOf("1.1 Spot: A A").find("two channels"), std::string::npos);
  EXPECT_NE(problemOf("1.510 Par x2: A B").find("ends at 512"),
            std::string::npos);
  EXPECT_NE(problemOf("1.1 A: R G B\n1.3 B: R").find("lies over 'A' at 1.3"),
            std::string::npos);
  EXPECT_NE(problemOf("1.1 A: R\n2.1 A: R").find("listed already"),
            std::string::npos);
}

// ── When ───────────────────────────────────────────────────────────────────

TEST(PhDmxTransmitter, SendsChangesAndKeepsAlive) {
  PhDmxTransmitter transmitter({PhDmxProtocol::Sacn, {}, 40.0f, false});
  std::vector<Heard> sent;
  const auto send = [&](int, const std::string &packet) {
    sent.push_back(*parsed(packet));
  };
  // Steps every 5 ms, as one that is woken all the time would.
  auto now = Clock::time_point(1h);
  PhDmxLevels levels;
  const auto run = [&](std::chrono::milliseconds time) {
    sent.clear();
    for (const auto end = now + time; now < end; now += 5ms)
      transmitter.step(now, levels, send);
    return sent.size();
  };
  EXPECT_EQ(run(100ms), 0u);
  levels[1] = {};
  EXPECT_EQ(run(200ms), 3u); // new, and twice more
  EXPECT_EQ(sent[2].sequence, sent[0].sequence + 2);
  EXPECT_EQ(run(8000ms), 10u); // every 0.8 s

  // A fade that moves faster than frames go: 40 a second, the newest each.
  int changes = 0;
  sent.clear();
  for (const auto end = now + 1000ms; now < end; now += 5ms) {
    levels[1][0] = static_cast<uint8_t>(++changes);
    transmitter.step(now, levels, send);
  }
  EXPECT_NEAR(double(sent.size()), 40.0, 1.0);
  EXPECT_GE(sent.back().levels[1], changes - 5);

  // A second universe does not make the first go again.
  run(200ms);
  levels[2] = {};
  run(200ms);
  EXPECT_EQ(sent.size(), 3u);
  EXPECT_EQ(sent[0].universe, 2);

  levels.erase(2);
  run(100ms);
  ASSERT_EQ(sent.size(), 3u);
  EXPECT_TRUE(sent[0].last && sent[2].last);
  EXPECT_EQ(sent[2].universe, 2);
}

TEST(PhDmxTransmitter, ArtNetsSequenceSkipsZero) {
  PhDmxTransmitter transmitter({PhDmxProtocol::ArtNet, {}, 44.0f, false});
  std::vector<int> sequence;
  const auto send = [&](int, const std::string &packet) {
    sequence.push_back(byteAt(packet, 12));
  };
  PhDmxLevels levels;
  auto now = Clock::time_point(1h);
  for (int i = 0; i < 300; ++i, now += 50ms) {
    levels[0][0] = static_cast<uint8_t>(i);
    transmitter.step(now, levels, send);
  }
  ASSERT_EQ(sequence.size(), 300u);
  EXPECT_EQ(sequence[0], 1);
  EXPECT_EQ(sequence[254], 255);
  EXPECT_EQ(sequence[255], 1);
}

// ── The device ─────────────────────────────────────────────────────────────

TEST(PhDmxOutputResource, ItsActuatorsAreTheRigsChannels) {
  Receiver receiver;
  auto output = outputTo(receiver, "3.10 Spot: Dimmer Pan:16=0.5 Shutter=1\n"
                                   "3.20 Fogger: Fog:switch\n");
  EXPECT_EQ(
      output->actuatorNames(),
      (std::vector<std::string>{"Level/Spot/Dimmer", "Level/Spot/Pan",
                                "Level/Spot/Shutter", "Switch/Fogger/Fog"}));
  EXPECT_FALSE(receiver.next(50ms)) << "sent while not in use";

  output->enable();
  auto heard = receiver.until([](const Heard &) { return true; });
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->universe, 3);
  EXPECT_EQ(heard->source, "Phantom Studio - Rig");
  EXPECT_EQ(heard->priority, 100);
  EXPECT_EQ(heard->levels[10], 0);
  EXPECT_EQ(heard->levels[11], 128); // half of 65535 is 0x8000
  EXPECT_EQ(heard->levels[12], 0);
  EXPECT_EQ(heard->levels[13], 255);

  EXPECT_TRUE(output->commandActuator("Spot/Dimmer", 0.2f));
  EXPECT_TRUE(output->commandActuator("Spot/Pan", 0.25f));
  EXPECT_TRUE(output->commandActuator("Fogger/Fog", 1.0f));
  heard = receiver.until([](const Heard &h) { return h.levels[20] == 255; });
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->levels[10], 51);
  EXPECT_EQ(heard->levels[11] << 8 | heard->levels[12], 16384);

  // Let go of, it is idle again.
  EXPECT_TRUE(output->releaseActuator("Spot/Pan"));
  heard = receiver.until([](const Heard &h) { return h.levels[11] == 128; });
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->levels[10], 51);
  EXPECT_EQ(output->status().severity, PhSeverity::Ok)
      << output->status().message;
  output->disable();
}

TEST(PhDmxOutputResource, StoppedItIsIdleAndSaysItIsGone) {
  Receiver receiver;
  auto output = outputTo(receiver, "1.1 Spot: Dimmer Shutter=1");
  output->commandActuator("Spot/Dimmer", 1.0f);
  output->commandActuator("Spot/Shutter", 0.0f);
  output->enable();
  ASSERT_TRUE(
      receiver.until([](const Heard &h) { return h.levels[1] == 255; }));
  output->disable();
  const auto heard = receiver.until([](const Heard &h) { return h.last; });
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->levels[1], 0);
  EXPECT_EQ(heard->levels[2], 255);

  // And does not come back as it was.
  output->enable();
  const auto again = receiver.until([](const Heard &h) { return !h.last; });
  ASSERT_TRUE(again);
  EXPECT_EQ(again->levels[1], 0);
  output->disable();
}

TEST(PhDmxOutputResource, StoppedItCanHoldTheLook) {
  Receiver receiver;
  auto output = outputTo(receiver, "1.1 Spot: Dimmer");
  output->setOnStop(PhDmxOnStop::Hold);
  output->commandActuator("Spot/Dimmer", 1.0f);
  output->enable();
  ASSERT_TRUE(receiver.until([](const Heard &) { return true; }));
  output->disable();
  const auto heard = receiver.until([](const Heard &h) { return h.last; });
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->levels[1], 255);
}

// Patching during a show: no light but the one patched is to notice.
TEST(PhDmxOutputResource, TheListIsEditedOnAir) {
  Receiver receiver;
  auto output = outputTo(receiver, "1.1 Spot: Dimmer");
  const auto dimmer = output->findActuator("Spot/Dimmer");
  output->commandActuator("Spot/Dimmer", 1.0f);
  output->enable();
  ASSERT_TRUE(receiver.until([](const Heard &) { return true; }));

  output->setFixtures("1.5 Spot: Dimmer\n1.1 Back: Dimmer=1\nnonsense\n");
  output->setPriority(120);
  std::optional<Heard> heard;
  bool ended = false;
  heard = receiver.until([&](const Heard &h) {
    ended = ended || h.last;
    return h.levels[5] == 255 && h.priority == 120;
  });
  ASSERT_TRUE(heard);
  EXPECT_FALSE(ended);
  EXPECT_EQ(output->findActuator("Spot/Dimmer"), dimmer);
  EXPECT_EQ(output->patch().rfind("1.5-5 Spot\n1.1-1 Back\nline 3: ", 0), 0u)
      << output->patch();
  EXPECT_TRUE(receiver.until([&](const Heard &) {
    return output->status().severity == PhSeverity::Warning;
  })) << output->status().message;
  output->disable();
}

TEST(PhDmxOutputResource, AUniverseTheProtocolHasNotIsAProblem) {
  PhDmxOutputResource output;
  output.setFixtures("0.1 Spot: Dimmer");
  EXPECT_NE(output.patch().find("sACN has 1 to 63999"), std::string::npos)
      << output.patch();
  EXPECT_TRUE(output.levels().empty());
  EXPECT_FALSE(output.setChannel(0, 1, 1.0f));
  output.setProtocol(PhDmxProtocol::ArtNet);
  EXPECT_EQ(output.patch(), "0.1-1 Spot\n");
  EXPECT_EQ(output.levels().size(), 1u);
}

TEST(PhDmxOutputResource, AnAddressItDoesNotHaveIsSaid) {
  PhDmxOutputResource output;
  output.setLocalAddress("192.0.2.77"); // of documentation: nobody's
  output.enable();
  for (int i = 0; i < 200 && output.status().severity != PhSeverity::Error; ++i)
    std::this_thread::sleep_for(5ms);
  EXPECT_NE(output.status().message.find("no address 192.0.2.77"),
            std::string::npos)
      << output.status().message;
  output.disable();
}

TEST(PhDmxOutputResource, AFixturesChannelIsItsOwn) {
  PhDmxOutputResource output;
  output.setFixtures("1.2 Spot: Dimmer");
  output.write(1, 1, {10, 20, 30});
  output.write(1, 512, {40, 50}); // the second has no room
  auto levels = output.levels();
  EXPECT_EQ(levels[1][0], 10);
  EXPECT_EQ(levels[1][1], 0);
  EXPECT_EQ(levels[1][2], 30);
  EXPECT_EQ(levels[1][511], 40);
  EXPECT_TRUE(output.setChannel(2, 1, 0.5f));
  EXPECT_FALSE(output.setChannel(2, 513, 0.5f));
  EXPECT_FALSE(output.setChannel(2, 1, std::nanf("")));
  EXPECT_EQ(output.levels()[2][0], 128);
  output.clearChannels();
  EXPECT_EQ(output.levels().size(), 1u);
  EXPECT_EQ(output.levels()[1][0], 0);
}

// ── The node ───────────────────────────────────────────────────────────────

TEST(PhDmxSendNode, PixelsRunOnOverUniverses) {
  auto output = std::make_shared<PhDmxOutputResource>();
  output->setFixtures("");
  PhDmxSendNode node;
  node.setDevice(PhRef<PhDmxOutputResource>(output));
  node.setUniverse(4);
  node.setChannelsPerUniverse(510);
  auto image = std::make_shared<PhImage>(200, 1, PhPixelFormat::RGBA8);
  for (int x = 0; x < 200; ++x) {
    image->data()[x * 4] = static_cast<uint8_t>(x);
    image->data()[x * 4 + 1] = 100;
    image->data()[x * 4 + 2] = 7;
    image->data()[x * 4 + 3] = 255;
  }
  node.startNode();
  node.findInput("values")->setValue(PhVariant(image));
  node.process();
  EXPECT_EQ(node.findOutput("channels")->value().toInt32(), 600);
  EXPECT_EQ(node.findOutput("lastUniverse")->value().toInt32(), 5);
  auto levels = output->levels();
  ASSERT_EQ(levels.size(), 2u);
  EXPECT_EQ(levels[4][3 * 169], 169);
  EXPECT_EQ(levels[4][3 * 169 + 2], 7);
  EXPECT_EQ(levels[4][510], 0);
  EXPECT_EQ(levels[5][0], 170); // the pixel after

  // Fewer values: the rest is given back.
  const float few[] = {0.0f, 2.0f, std::numeric_limits<float>::quiet_NaN()};
  auto tensor = PhTensor::fromFloats({3}, few);
  node.findInput("values")->setValue(PhVariant(tensor));
  node.process();
  levels = output->levels();
  ASSERT_EQ(levels.size(), 1u);
  EXPECT_EQ(levels[4][1], 255);
  EXPECT_EQ(levels[4][2], 0);
  EXPECT_EQ(levels[4][3], 0);

  node.stopNode();
  EXPECT_TRUE(output->levels().empty());
}

TEST(PhDmxSendNode, ChannelsAreLevelsInTheirOrder) {
  auto output = std::make_shared<PhDmxOutputResource>();
  output->setFixtures("");
  PhDmxSendNode node;
  node.setDevice(PhRef<PhDmxOutputResource>(output));
  node.setUniverse(1);
  node.setAddress(3);
  node.startNode();
  node.findInput("values")->setValue(PhVariant(
      std::make_shared<PhChannels>(std::make_shared<const PhChannels::Names>(
                                       PhChannels::Names{"red", "green"}),
                                   std::vector<double>{1.0, 0.2})));
  node.process();
  EXPECT_EQ(node.findOutput("channels")->value().toInt32(), 2);
  const auto levels = output->levels();
  ASSERT_EQ(levels.size(), 1u);
  EXPECT_EQ(levels.at(1)[2], 255);
  EXPECT_EQ(levels.at(1)[3], 51);
  node.stopNode();
}

TEST(PhDmxSendNode, HeldPixelsStay) {
  auto output = std::make_shared<PhDmxOutputResource>();
  output->setFixtures("");
  output->setOnStop(PhDmxOnStop::Hold);
  PhDmxSendNode node;
  node.setDevice(PhRef<PhDmxOutputResource>(output));
  node.setAddress(511);
  node.startNode();
  node.findInput("values")->setValue(PhVariant(1.0f));
  node.process();
  EXPECT_EQ(output->levels()[1][510], 255);
  node.stopNode();
  EXPECT_EQ(output->levels()[1][510], 255);
}

// Loaded, the node has the device send, as every node that uses one does.
TEST(PhDmxSendNode, TheDeviceSendsWhileItIsLoaded) {
  Receiver receiver;
  auto output = outputTo(receiver, "");
  PhDmxSendNode node;
  node.setDevice(PhRef<PhDmxOutputResource>(output));
  node.loadNode();
  node.startNode();
  node.findInput("values")->setValue(PhVariant(1.0f));
  node.process();
  EXPECT_TRUE(
      receiver.until([](const Heard &h) { return h.levels[1] == 255; }));
  node.stopNode();
  node.unloadNode();
  EXPECT_TRUE(receiver.until([](const Heard &h) { return h.last; }));
  EXPECT_FALSE(output->isStreaming());
}
