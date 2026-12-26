#include "PhDmxRecording.hpp"

#include <core/PhHostClock.hpp>
#include <core/PhRef.hpp>
#include <device/sensor/PhValues.hpp>
#include <network/PhNetworkServer.hpp>
#include <network/PhUdpSocket.hpp>
#include <resource/device/PhGraphValuesResource.hpp>
#include <resource/device/PhSensorPlaybackResource.hpp>
#include <resource/device/PhSensorRecorderResource.hpp>
#include "PhDmxInputResource.hpp"
#include "PhDmxOutputResource.hpp"
#include "PhDmxPackets.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What a console sent, recorded to a file, played back and sent on.
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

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

PhDmxFrame frameOf(int universe, std::vector<uint8_t> levels,
                   bool live = true) {
  PhDmxFrame frame;
  frame.universe = universe;
  frame.live = live;
  std::copy(levels.begin(), levels.end(), frame.levels.begin());
  return frame;
}

// A console without a network.
class FakeConsole : public PhSensorSourceResource {
public:
  std::shared_ptr<PhDmxSensor> one = std::make_shared<PhDmxSensor>(
                                   PhDmxInputResource::sensorNameOf(1), 8),
                               two = std::make_shared<PhDmxSensor>(
                                   PhDmxInputResource::sensorNameOf(2), 8);
  FakeConsole() { setSensors({one, two}); }
};

class PhDmxRecordingTest : public ::testing::Test {
protected:
  void SetUp() override {
    phRegisterSensorRecordingCodec(phDmxRecordingCodec());
    file = std::filesystem::temp_directory_path() /
           (std::string("ph_dmx_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name() +
            ".mcap");
    std::filesystem::remove(file);
  }
  void TearDown() override {
    phUnregisterSensorRecordingCodec(PhDmxFrame::kKind);
    std::filesystem::remove(file);
  }
  std::filesystem::path file;
};

} // namespace

TEST_F(PhDmxRecordingTest, ATakeHoldsEveryUniverseAsItWas) {
  PhDmxSensor one("Universe 1", 8), seven("Universe 7", 8);
  // Said before the take began, and never again.
  seven.publish(frameOf(7, {70, 71}));

  PhSensorRecordingWriter writer;
  std::string error;
  ASSERT_TRUE(writer.open(file, "DmxInputResource", "Desk", error)) << error;
  ASSERT_TRUE(writer.record(one));
  ASSERT_TRUE(writer.record(seven));
  PhDmxFrame full = frameOf(1, {1, 2, 3});
  full.levels[511] = 255;
  one.publish(full);
  one.publish(frameOf(1, {4}, false));
  ASSERT_TRUE(writer.record(one));
  writer.close();
  EXPECT_EQ(writer.counts().messages, 3u);
  EXPECT_EQ(writer.counts().lost, 0u);

  PhSensorRecordingReader reader;
  ASSERT_TRUE(reader.open(file, error)) << error;
  ASSERT_EQ(reader.sensors().size(), 2u);
  EXPECT_TRUE(reader.sensors()[0].readable);
  EXPECT_EQ(reader.sensors()[1].name, "Universe 7");
  const auto codec = phSensorRecordingCodec(PhDmxFrame::kKind);
  std::map<std::string, std::vector<PhDmxFrame>> read;
  ASSERT_TRUE(reader.read(0, [&](size_t sensor, int64_t, uint64_t sequence,
                                 std::span<const std::byte> data) {
    PhDmxSensor into("into", 1);
    EXPECT_TRUE(codec->play(into, data, sequence));
    read[reader.sensors()[sensor].name].push_back(*into.latest());
    return true;
  }));
  ASSERT_EQ(read["Universe 1"].size(), 2u);
  EXPECT_EQ(read["Universe 1"][0].levels, full.levels);
  EXPECT_TRUE(read["Universe 1"][0].live);
  EXPECT_EQ(read["Universe 1"][1].levels[0], 4);
  EXPECT_FALSE(read["Universe 1"][1].live);
  ASSERT_EQ(read["Universe 7"].size(), 1u);
  EXPECT_EQ(read["Universe 7"][0].universe, 7);
  EXPECT_EQ(read["Universe 7"][0].levels[1], 71);
}

TEST_F(PhDmxRecordingTest, WhatDoesNotReadIsLeftOut) {
  PhCdrWriter cdr;
  phWriteRosHeader(cdr, {});
  cdr.write(int32_t{1});
  cdr.write(uint8_t{1});
  cdr.writeSequence(std::span<const uint8_t>(std::vector<uint8_t>(513, 9)));
  const auto many = cdr.take();
  PhDmxSensor into("into", 1);
  const auto codec = phDmxRecordingCodec();
  EXPECT_FALSE(codec->play(into, many, 1)) << "a universe has 512";
  EXPECT_FALSE(codec->play(into, std::span(many).first(20), 1));
  EXPECT_EQ(into.latest(), nullptr);
}

// From Art-Net packets to the levels of an sACN output.
TEST_F(PhDmxRecordingTest, AConsolesShowLightsTheStageWithoutIt) {
  PhNetworkServer network;
  ASSERT_TRUE(network.initialize());
  uint16_t port = 0;
  {
    PhUdpSocket free;
    ASSERT_TRUE(free.bind(PhEndpoint(PhIpAddress::any(), 0)));
    port = free.localEndpoint().port();
  }
  auto input = std::make_shared<PhDmxInputResource>();
  input->setNetworkServer(&network);
  input->setPort(port);
  input->setProtocol(PhDmxProtocol::ArtNet);
  input->setUniverses("1-2");

  PhSensorRecorderResource recorder;
  recorder.setDevice(PhRef<PhSensorSourceResource>(input));
  recorder.setPath(file.string());
  recorder.startRecording();
  ASSERT_TRUE(recorder.isRecording()) << recorder.status().message;
  ASSERT_TRUE(eventually([&] {
    return input->status().message.find("nothing heard yet") !=
           std::string::npos;
  })) << input->status().message;

  PhUdpSocket console;
  ASSERT_TRUE(console.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  uint8_t sequence = 0;
  const auto send = [&](int universe, uint8_t level) {
    PhDmxUniverse levels{};
    levels[4] = level;
    const std::string packet = phArtDmxPacket(universe, ++sequence, levels);
    console.sendTo(packet.data(), packet.size(),
                   PhEndpoint(PhIpAddress::loopback(), port));
  };
  for (int i = 1; i <= 20; ++i) {
    send(1, static_cast<uint8_t>(i * 10));
    send(2, static_cast<uint8_t>(255 - i));
    std::this_thread::sleep_for(10ms);
  }
  ASSERT_TRUE(eventually([&] {
    return input->channel(1, 5) * 255.0f > 199.5f &&
           input->channel(2, 5) * 255.0f < 235.5f;
  }));
  std::this_thread::sleep_for(20ms);
  recorder.stopRecording();
  EXPECT_FALSE(input->isEnabled());
  ASSERT_TRUE(std::filesystem::exists(file)) << recorder.status().message;
  input.reset();
  network.finalize();

  auto playback = std::make_shared<PhSensorPlaybackResource>();
  playback->setPath(file.string());
  playback->setRepeat(false);
  ASSERT_EQ(playback->sensors().size(), 2u) << playback->status().message;
  PhDmxOutputResource output;
  output.setFixtures("");
  output.setHost("127.0.0.1");
  output.setPort(port); // nobody hears it
  output.setSource(PhRef<PhSensorSourceResource>(playback));
  output.enable();
  EXPECT_TRUE(playback->isEnabled()) << "in use by the output";
  std::vector<int> seen;
  EXPECT_TRUE(eventually([&] {
    auto levels = output.levels();
    if (!levels.contains(1) || !levels.contains(2))
      return false;
    if (seen.empty() || seen.back() != levels[1][4])
      seen.push_back(levels[1][4]);
    return levels[1][4] == 200 && levels[2][4] == 235;
  })) << output.status().message;
  EXPECT_GT(seen.size(), 5u) << "at the pace it was recorded";
  EXPECT_TRUE(std::ranges::is_sorted(seen));

  // The take is over, and the lights stay.
  const auto first = playback->find<PhDmxSensor>("Universe 1");
  EXPECT_TRUE(eventually([&] { return !first->latest()->live; }));
  EXPECT_EQ(output.levels()[1][4], 200);
  output.disable();
  EXPECT_FALSE(playback->isEnabled());
}

TEST(PhDmxOutputSource, IsUnderWhatIsWrittenAndCommanded) {
  auto console = std::make_shared<FakeConsole>();
  PhDmxOutputResource output;
  output.setFixtures("1.2 Spot: Dimmer=0.2\n3.1 Fog: Dimmer=0.4");
  output.setSource(PhRef<PhSensorSourceResource>(console));
  EXPECT_EQ(output.levels()[1][1], 51) << "nothing heard yet";
  EXPECT_FALSE(output.levels().contains(2));

  console->one->publish(frameOf(1, {10, 20, 30, 40}));
  auto levels = output.levels();
  EXPECT_EQ(levels[1][0], 10);
  EXPECT_EQ(levels[1][1], 20) << "nothing commands it";
  EXPECT_EQ(levels[3][0], 102) << "a universe the source does not have";

  output.write(1, 3, {99});
  ASSERT_TRUE(output.commandActuator("Spot/Dimmer", 1.0f));
  levels = output.levels();
  EXPECT_EQ(levels[1][0], 10);
  EXPECT_EQ(levels[1][1], 255);
  EXPECT_EQ(levels[1][2], 99);
  EXPECT_EQ(levels[1][3], 40);

  output.clear(1, 3, 1);
  output.releaseActuator("Spot/Dimmer");
  levels = output.levels();
  EXPECT_EQ(levels[1][1], 20) << "the source's again";
  EXPECT_EQ(levels[1][2], 30);

  output.setSource({});
  levels = output.levels();
  EXPECT_EQ(levels[1][0], 0);
  EXPECT_EQ(levels[1][1], 51);
}

// Two universes that change one after the other are one picture: half of it a
// frame later would show.
TEST(PhDmxOutputSource, ItsUniversesGoOutTogether) {
  auto console = std::make_shared<FakeConsole>();
  PhUdpSocket node;
  ASSERT_TRUE(node.bind(PhEndpoint(PhIpAddress::loopback(), 0)));
  node.setBlocking(false);
  PhDmxOutputResource output;
  output.setProtocol(PhDmxProtocol::ArtNet);
  output.setFixtures("");
  output.setHost("127.0.0.1");
  output.setPort(node.localEndpoint().port());
  output.setRate(2.0f); // the next frame is half a second away
  output.setSource(PhRef<PhSensorSourceResource>(console));
  output.enable();

  std::map<int, Clock::time_point> at;
  const auto end = Clock::now() + 5s;
  std::this_thread::sleep_for(100ms);
  console->one->publish(frameOf(1, {11}));
  std::this_thread::sleep_for(500us);
  console->two->publish(frameOf(2, {22}));
  while (at.size() < 2 && Clock::now() < end) {
    if (!node.waitReadable(50ms))
      continue;
    char buffer[2048];
    PhEndpoint from;
    const long n = node.receiveFrom(buffer, sizeof(buffer), from);
    if (n <= 0)
      continue;
    if (const auto packet =
            phArtDmxRead(std::string(buffer, static_cast<size_t>(n))))
      at.try_emplace(packet->universe, Clock::now());
  }
  output.disable();
  ASSERT_EQ(at.size(), 2u);
  EXPECT_LT(std::chrono::abs(at[2] - at[1]), 250ms);
}

TEST(PhDmxOutputSource, WhatIsWrongWithItIsSaid) {
  PhDmxOutputResource output;
  output.setFixtures("");
  output.setHost("127.0.0.1");
  output.setPort(9);
  const auto says = [&](const std::string &what) {
    return eventually([&] {
      return output.status().message.find(what) != std::string::npos;
    });
  };
  output.enable();
  EXPECT_TRUE(says("choose a source")) << output.status().message;

  output.setSource(
      PhRef<PhSensorSourceResource>(std::make_shared<PhGraphValuesResource>()));
  EXPECT_TRUE(says("has no DMX")) << output.status().message;

  // Art-Net's first, where sACN has none.
  auto console = std::make_shared<FakeConsole>();
  console->one->publish(frameOf(0, {1}));
  console->two->publish(frameOf(2, {2}));
  output.setSource(PhRef<PhSensorSourceResource>(console));
  EXPECT_TRUE(says("Universe 0 of the source is not sent"))
      << output.status().message;
  EXPECT_EQ(output.levels().size(), 1u);
  output.disable();
}
