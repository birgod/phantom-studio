// LTC in and out of the engine: a reader on an input of a device, and a
// generator node on the mix. The engine's own audio server, with devices that
// are driven by hand.

#include <PhEngine.hpp>
#include <audio/PhLtc.hpp>
#include <audio/device/PhAudioMixSettings.hpp>
#include <audio/device/PhAudioOutputLink.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhFrameStamp.hpp>
#include <device/sensor/PhSensors.hpp>
#include <network/PhArtNet.hpp>
#include <resource/PhResourceClaim.hpp>
#include <resource/audio/PhMicrophoneResource.hpp>
#include <resource/device/PhArtNetTimecodeResource.hpp>
#include <resource/device/PhLtcReaderResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/time/PhTimecodeGeneratorNode.hpp>
#include "PhFakeAudioBackend.hpp"

#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

class PhLtcDeviceTest : public ::testing::Test {
protected:
  static constexpr int kInputs = 2;
  static constexpr int kBlock = 480;

  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    desk = std::make_shared<FakeBackend>("desk", "out");
    desk->hardwareChannels = 1;
    rack = std::make_shared<FakeBackend>("rack", "iface");
    rack->hardwareChannels = kInputs;
    server->registerBackend(desk);
    server->registerBackend(rack);
    server->setOutputDeviceId("desk:out");
    output = desk->last;
    ASSERT_NE(output, nullptr);
    rate = server->sampleRate();

    mic = std::make_shared<PhMicrophoneResource>();
    mic->setChannel(1); // the code is on the interface's second input
    server->setInputDevices({{mic->getId(), "rack:iface"}});
    reader = std::make_shared<PhLtcReaderResource>();
    reader->setInput(PhRef<PhMicrophoneResource>(mic));
  }

  void TearDown() override {
    use.setActive(false);
    reader.reset();
    mic.reset();
    server->setInputDevices({});
    server->setOutputDeviceId("");
    server->unregisterBackend("desk");
    server->unregisterBackend("rack");
  }

  void listen() {
    use.set(reader);
    use.setActive(true);
    // It opens its input on its own thread.
    for (int i = 0; i < 400 && !rack->last; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_TRUE(rack->last);
  }

  // `samples` of code at `rate`, from frame `from`, through the interface.
  void play(PhFrameRate timecodeRate, bool drop, double from, int samples,
            bool realTime = false, double speed = 1.0) {
    PhLtcEncoder encoder(rate);
    encoder.setRate(timecodeRate, drop);
    const double step = speed / encoder.samplesPerFrame();
    std::vector<float> code(kBlock);
    for (int done = 0; done < samples; done += kBlock) {
      encoder.render(code.data(), kBlock, from + played * step, step);
      played += kBlock;
      auto &buffer = rack->last->buffer();
      buffer.assign(static_cast<size_t>(kBlock) * kInputs, 0.0f);
      for (int f = 0; f < kBlock; ++f)
        buffer[static_cast<size_t>(f) * kInputs + 1] = code[f];
      rack->last->pump(kBlock);
      if (realTime)
        std::this_thread::sleep_for(std::chrono::microseconds(
            static_cast<int64_t>(kBlock * 1e6 / rate)));
    }
  }

  // The newest sample, once the reader has published one past `count`.
  PhTimecodeSensor::FramePtr newest(uint64_t count = 0) {
    auto sensor = reader->find<PhTimecodeSensor>();
    for (int i = 0; i < 500 && sensor->frameCount() <= count; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    // Let the publisher catch up with everything written.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    return sensor->latest();
  }

  PhAudioServer *server = nullptr;
  std::shared_ptr<FakeBackend> desk;
  std::shared_ptr<FakeBackend> rack;
  PhNullAudioDevice *output = nullptr;
  int rate = 48000;
  std::shared_ptr<PhMicrophoneResource> mic;
  std::shared_ptr<PhLtcReaderResource> reader;
  PhResourceClaim<PhLtcReaderResource> use;
  int64_t played = 0;
};

TEST_F(PhLtcDeviceTest, AReaderHearsItsInputsChannelAndTellsTheRate) {
  listen();
  const auto hour = [](PhFrameRate r, bool drop) {
    return static_cast<double>(PhTimecode(1, 0, 0, 0, r, drop).toFrameNumber());
  };
  struct Case {
    PhFrameRate rate;
    bool drop;
  };
  for (const Case c :
       {Case{PhFrameRate::Fps_30, false}, Case{PhFrameRate::Fps_2997, false},
        Case{PhFrameRate::Fps_2997, true}, Case{PhFrameRate::Fps_25, false}}) {
    played = 0;
    const uint64_t count = reader->find<PhTimecodeSensor>()->frameCount();
    play(c.rate, c.drop, hour(c.rate, c.drop), rate * 3);
    const auto frame = newest(count);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->timecode.rate(), c.rate);
    EXPECT_EQ(frame->timecode.isDropFrame(), c.drop);
    EXPECT_EQ(frame->timecode.toString().substr(0, 7), "01:00:0");
    EXPECT_NEAR(frame->speed, 1.0, 0.01);
    EXPECT_TRUE(frame->running);
    // A gap between the cases, so each is heard from its start.
    std::vector<float> &buffer = rack->last->buffer();
    buffer.assign(static_cast<size_t>(rate) * kInputs, 0.0f);
    rack->last->pump(rate);
  }
  EXPECT_NE(reader->getStatus().message.find("Reading"), std::string::npos)
      << reader->getStatus().message;
}

TEST_F(PhLtcDeviceTest, ARateCanBeSaidWhenTheCodeIsNotAtRealTime) {
  reader->setDetectRate(false);
  reader->setRate(PhTimecodeRate::Fps_24);
  listen();
  // 24 fps wound 20 % fast: it sounds like 29 -- and the labels say nothing
  // until a second rolls over. Told the rate, the speed is right at once.
  play(PhFrameRate::Fps_24, false, 1000.0, rate / 2, false, 1.2);
  const auto frame = newest();
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->timecode.rate(), PhFrameRate::Fps_24);
  EXPECT_NEAR(frame->speed, 1.2, 0.01);
}

TEST_F(PhLtcDeviceTest, TheCodeStoppingIsASample) {
  reader->setFreewheel(0.05);
  listen();
  play(PhFrameRate::Fps_25, false, 2500.0, rate);
  ASSERT_TRUE(newest());
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  const auto frame = reader->find<PhTimecodeSensor>()->latest();
  EXPECT_FALSE(frame->running);
  EXPECT_EQ(frame->speed, 0.0);
  EXPECT_FALSE(reader->isStreaming());
  EXPECT_NE(reader->getStatus().message.find("Stopped"), std::string::npos)
      << reader->getStatus().message;
}

// Heard in real time, the code read now is the code arriving now: a frame's
// time is the sample it began on, not when a thread got to it.
TEST_F(PhLtcDeviceTest, AFramesTimeIsWhenItWasHeard) {
  listen();
  const double from = 90000.0;
  play(PhFrameRate::Fps_25, false, from, rate, true);
  ASSERT_TRUE(newest());
  const auto at =
      phTimecodeAt(*reader->find<PhTimecodeSensor>(), PhFrameStamp::now());
  ASSERT_TRUE(at);
  // Where the last sample written was, counted on to now (20 ms of waiting).
  const double expected = from + played / (rate / 25.0) + 0.02 * 25.0;
  EXPECT_NEAR(at->frames, expected, 1.5);
}

// ── Generator ──────────────────────────────────────────────────────────────

namespace {

// What the mix put on the speaker, read back as code.
struct Listener {
  PhLtcDecoder decoder;
  std::vector<PhLtcFrame> frames;
  explicit Listener(double rate) : decoder(rate) {}
  void hear(const std::vector<float> &mono) {
    decoder.write(mono.data(), static_cast<int>(mono.size()));
    PhLtcFrame frame;
    while (decoder.next(frame))
      frames.push_back(frame);
  }
};

} // namespace

TEST_F(PhLtcDeviceTest, AGeneratorSendsItsCodeOnTheMix) {
  PhGraphScene scene;
  auto *ltc = static_cast<PhTimecodeGeneratorNode *>(
      scene.addNode(std::make_shared<PhTimecodeGeneratorNode>()));
  ltc->setRate(PhTimecodeRate::Fps_25);
  ltc->setStart("10:00:00:00");
  ltc->setPlayOnStart(true);
  scene.load();
  scene.start();

  Listener ear(rate);
  auto run = [&](int blocks) {
    for (int i = 0; i < blocks; ++i) {
      ltc->process();
      output->pump(kBlock);
      ear.hear(output->buffer());
    }
  };
  run(200); // two seconds
  ASSERT_GE(ear.frames.size(), 45u);
  EXPECT_EQ(ear.frames.front().timecode.toString().substr(0, 8), "10:00:00");
  for (size_t i = 1; i < ear.frames.size(); ++i)
    EXPECT_EQ(ear.frames[i].timecode.toFrameNumber(),
              ear.frames[i - 1].timecode.toFrameNumber() + 1);
  EXPECT_EQ(ltc->findOutput("timecode")->value().toString().substr(0, 8),
            "10:00:01");

  // Located, it carries on from there.
  ltc->findInput("locateTo")->setValue(PhVariant(std::string("10:00:30:00")));
  ltc->findInput("locate")->receivePulse(PhVariant(1));
  const size_t before = ear.frames.size();
  run(100);
  ASSERT_GT(ear.frames.size(), before);
  EXPECT_EQ(ear.frames.back().timecode.toString().substr(0, 8), "10:00:30");

  // Stopped, it is silent.
  ltc->findInput("stop")->receivePulse(PhVariant(1));
  run(2);
  run(10);
  for (float s : output->buffer())
    EXPECT_EQ(s, 0.0f);
  EXPECT_FALSE(ltc->findOutput("running")->value().toBool());
  scene.stop();
  scene.unload();
}

// Regenerating: a reader's code, sent on again.
TEST_F(PhLtcDeviceTest, AGeneratorFollowsATimecodeDevice) {
  listen();
  PhGraphScene scene;
  auto *ltc = static_cast<PhTimecodeGeneratorNode *>(
      scene.addNode(std::make_shared<PhTimecodeGeneratorNode>()));
  ltc->setRate(PhTimecodeRate::Fps_25);
  ltc->setSource(PhTimecodeGeneratorSource::Timecode);
  ltc->setDevice(PhRef<PhSensorSourceResource>(reader));
  scene.load();
  scene.start();

  // In real time, so the two clocks agree.
  Listener ear(rate);
  const double from =
      PhTimecode(2, 0, 0, 0, PhFrameRate::Fps_25).toFrameNumber();
  PhLtcEncoder encoder(rate);
  encoder.setRate(PhFrameRate::Fps_25, false);
  const double step = 1.0 / encoder.samplesPerFrame();
  std::vector<float> code(kBlock);
  for (int i = 0; i < 150; ++i) {
    encoder.render(code.data(), kBlock, from + played * step, step);
    played += kBlock;
    auto &buffer = rack->last->buffer();
    buffer.assign(static_cast<size_t>(kBlock) * kInputs, 0.0f);
    for (int f = 0; f < kBlock; ++f)
      buffer[static_cast<size_t>(f) * kInputs + 1] = code[f];
    rack->last->pump(kBlock);
    ltc->process();
    output->pump(kBlock);
    ear.hear(output->buffer());
    std::this_thread::sleep_for(
        std::chrono::microseconds(static_cast<int64_t>(kBlock * 1e6 / rate)));
  }
  ASSERT_GE(ear.frames.size(), 10u);
  // The last frame sent is the one arriving, give or take the time it took
  // to be heard and sent on.
  const double arriving = from + played * step;
  EXPECT_NEAR(static_cast<double>(ear.frames.back().timecode.toFrameNumber()),
              arriving, 3.0);
  scene.stop();
  scene.unload();
}

// ── Art-Net ────────────────────────────────────────────────────────────────

TEST(PhArtNetTimecode, PacketsAreTheBytesTheSpecificationSays) {
  const PhTimecode tc(12, 34, 56, 20, PhFrameRate::Fps_2997, true);
  const std::string packet = phArtNetTimecodePacket(tc, 3);
  ASSERT_EQ(packet.size(), 19u);
  const unsigned char expected[19] = {'A', 'r',  't',  '-', 'N', 'e', 't',
                                      0,   0x00, 0x97, 0,   14,  0,   3,
                                      20,  56,   34,   12,  2};
  for (size_t i = 0; i < 19; ++i)
    EXPECT_EQ(static_cast<unsigned char>(packet[i]), expected[i]) << i;

  const auto back = phArtNetParseTimecode(packet);
  ASSERT_TRUE(back);
  EXPECT_EQ(back->stream, 3);
  EXPECT_EQ(back->timecode.toString(), "12:34:56;20");
  EXPECT_EQ(
      phArtNetTimecodePacket(PhTimecode(1, 0, 0, 0, PhFrameRate::Fps_2398))
          .back(),
      0)
      << "23.976 goes as Film";
  EXPECT_FALSE(phArtNetParseTimecode("Art-Net"));
  std::string other = packet;
  other[9] = 0x50; // OpDmx
  EXPECT_FALSE(phArtNetParseTimecode(other));
  other = packet;
  other[14] = 30; // no frame 30 at 29.97
  EXPECT_FALSE(phArtNetParseTimecode(other));
}

TEST_F(PhLtcDeviceTest, AGeneratorsArtNetIsHeardByAReceiver) {
  auto receiver = std::make_shared<PhArtNetTimecodeResource>();
  PhResourceClaim<PhArtNetTimecodeResource> hold;
  hold.set(receiver);
  hold.setActive(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  if (receiver->getStatus().message.find("Cannot listen") != std::string::npos)
    GTEST_SKIP() << "port 6454 is held by another program";

  PhGraphScene scene;
  auto *gen = static_cast<PhTimecodeGeneratorNode *>(
      scene.addNode(std::make_shared<PhTimecodeGeneratorNode>()));
  gen->setRate(PhTimecodeRate::Fps_25);
  gen->setSendLtc(false);
  gen->setSendArtNet(true);
  gen->setArtNetHost("127.0.0.1");
  gen->setStart("03:00:00:00");
  gen->setPlayOnStart(true);
  scene.load();
  scene.start();
  for (int i = 0; i < 50; ++i) {
    gen->process();
    output->pump(kBlock); // the mix clock the code counts on
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto frame = receiver->find<PhTimecodeSensor>()->latest();
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->timecode.rate(), PhFrameRate::Fps_25);
  EXPECT_EQ(frame->timecode.toString().substr(0, 7), "03:00:0");
  EXPECT_GE(frame->timecode.frames(), 10);
  EXPECT_TRUE(frame->running);
  EXPECT_EQ(frame->speed, 1.0);
  scene.stop();
  scene.unload();
}
