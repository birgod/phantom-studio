// LTC in and out of the engine: a reader on an input of a device, and a
// generator node on the mix. The engine's own audio server, with devices that
// are driven by hand.

#include <PhEngine.hpp>
#include <audio/PhLtc.hpp>
#include <audio/device/PhAudioMixSettings.hpp>
#include <audio/device/PhAudioOutputLink.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLease.hpp>
#include <device/sensor/PhSensors.hpp>
#include <graph/PhGraphPort.hpp>
#include <network/PhArtNet.hpp>
#include <resource/audio/PhMicrophoneResource.hpp>
#include <resource/device/PhArtNetTimecodeResource.hpp>
#include <resource/device/PhLtcReaderResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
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
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhAudioServer>();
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
    server->setInputDevices({{mic->id(), "rack:iface"}});
    reader = std::make_shared<PhLtcReaderResource>();
    reader->setInput(PhRef<PhMicrophoneResource>(mic));
  }

  void TearDown() override {
    use.reset();
    reader.reset();
    mic.reset();
    server->setInputDevices({});
    server->setOutputDeviceId("");
    server->unregisterBackend("desk");
    server->unregisterBackend("rack");
  }

  void listen() {
    use = PhLease(reader);
    // It opens its input on its own thread.
    for (int i = 0; i < 400 && !rack->last; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_TRUE(rack->last);
  }

  // The next block of code, through the interface.
  void playBlock(PhLtcEncoder &encoder, double from, double step) {
    std::vector<float> code(kBlock);
    encoder.render(code.data(), kBlock, from + played * step, step);
    played += kBlock;
    auto &buffer = rack->last->buffer();
    buffer.assign(static_cast<size_t>(kBlock) * kInputs, 0.0f);
    for (int f = 0; f < kBlock; ++f)
      buffer[static_cast<size_t>(f) * kInputs + 1] = code[f];
    rack->last->pump(kBlock);
  }

  // `samples` of code at `rate`, from frame `from`, as fast as it goes.
  void play(PhFrameRate timecodeRate, bool drop, double from, int samples,
            double speed = 1.0) {
    PhLtcEncoder encoder(rate);
    encoder.setRate(timecodeRate, drop);
    for (int done = 0; done < samples; done += kBlock)
      playBlock(encoder, from, speed / encoder.samplesPerFrame());
  }

  // When a device that handed over its first block at `startNs` hands over
  // block `block`. Waited for by the clock: sleeping a block's length each
  // time adds up every late wake-up.
  int64_t blockTimeNs(int64_t startNs, int block) const {
    return startNs + static_cast<int64_t>(block * (kBlock * 1e9 / rate));
  }
  static void waitUntil(int64_t timeNs) {
    std::this_thread::sleep_for(
        std::chrono::nanoseconds(timeNs - PhFrameStamp::now()));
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
  PhLease<PhLtcReaderResource> use;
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
  EXPECT_NE(reader->status().message.find("Reading"), std::string::npos)
      << reader->status().message;
}

TEST_F(PhLtcDeviceTest, ARateCanBeSaidWhenTheCodeIsNotAtRealTime) {
  reader->setDetectRate(false);
  reader->setRate(PhTimecodeRate::Fps_24);
  listen();
  // 24 fps wound 20 % fast: it sounds like 29 -- and the labels say nothing
  // until a second rolls over. Told the rate, the speed is right at once.
  play(PhFrameRate::Fps_24, false, 1000.0, rate / 2, 1.2);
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
  EXPECT_NE(reader->status().message.find("Stopped"), std::string::npos)
      << reader->status().message;
}

// A frame's time is the sample it began on, not when a thread got to it: the
// blocks that complete a frame (the first of each four) come 9 ms late here.
TEST_F(PhLtcDeviceTest, AFramesTimeIsWhenItWasHeard) {
  reader->setFreewheel(10.0); // no stop published while the test is held up
  listen();
  const double from = 90000.0;
  PhLtcEncoder encoder(rate);
  encoder.setRate(PhFrameRate::Fps_25, false);
  const double step = 1.0 / encoder.samplesPerFrame();
  constexpr int kBlocks = 100;
  const int64_t start = PhFrameStamp::now();
  for (int i = 0; i < kBlocks; ++i) {
    waitUntil(blockTimeNs(start, i) + (i % 4 == 0 ? 9'000'000 : 0));
    playBlock(encoder, from, step);
  }
  ASSERT_TRUE(newest());
  // A block is handed over as its last sample is captured. Asked about that
  // moment rather than now, so it does not matter how long ago it was.
  const auto at = phTimecodeAt(*reader->find<PhTimecodeSensor>(),
                               blockTimeNs(start, kBlocks - 1));
  ASSERT_TRUE(at);
  EXPECT_TRUE(at->frame.running);
  EXPECT_NEAR(at->frames, from + played * step, 0.1); // 4 ms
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
      scene.graph().addNode(std::make_shared<PhTimecodeGeneratorNode>()));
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
  ltc->findInput("locate")->receivePulse();
  const size_t before = ear.frames.size();
  run(100);
  ASSERT_GT(ear.frames.size(), before);
  EXPECT_EQ(ear.frames.back().timecode.toString().substr(0, 8), "10:00:30");

  // Stopped, it is silent.
  ltc->findInput("stop")->receivePulse();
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
      scene.graph().addNode(std::make_shared<PhTimecodeGeneratorNode>()));
  ltc->setRate(PhTimecodeRate::Fps_25);
  ltc->setSource(PhTimecodeGeneratorSource::Timecode);
  ltc->setDevice(PhRef<PhSensorSourceResource>(reader));
  scene.load();
  scene.start();

  // In real time, so the two clocks agree.
  const int64_t start = PhFrameStamp::now();
  Listener ear(rate);
  const double from =
      PhTimecode(2, 0, 0, 0, PhFrameRate::Fps_25).toFrameNumber();
  PhLtcEncoder encoder(rate);
  encoder.setRate(PhFrameRate::Fps_25, false);
  const double step = 1.0 / encoder.samplesPerFrame();
  for (int i = 0; i < 150; ++i) {
    waitUntil(blockTimeNs(start, i));
    playBlock(encoder, from, step);
    ltc->process();
    output->pump(kBlock);
    ear.hear(output->buffer());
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
  const PhLease hold(receiver);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  if (receiver->status().message.find("Cannot listen") != std::string::npos)
    GTEST_SKIP() << "port 6454 is held by another program";

  PhGraphScene scene;
  auto *gen = static_cast<PhTimecodeGeneratorNode *>(
      scene.graph().addNode(std::make_shared<PhTimecodeGeneratorNode>()));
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
