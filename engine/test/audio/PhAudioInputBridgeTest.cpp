// Inputs: a recording device listened to once however many want it, an input
// being some of that device's channels, and what was captured reaching the
// mix across two clocks.
//
// Driven by hand, like the output tests: the test decides when the input
// device has captured a block and when the output device asks for one, which
// is the only way to say anything exact about two clocks.

#include "PhFakeAudioBackend.hpp"
#include <PhAudioInputBridge.hpp>
#include <PhAudioOutputLink.hpp>
#include <PhAudioServer.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace {

// The desk's own stereo output, and a four-input interface the inputs are on.
struct Harness {
  static constexpr int kInputs = 4;

  PhAudioServer server;
  std::shared_ptr<FakeBackend> desk =
      std::make_shared<FakeBackend>("desk", "out");
  std::shared_ptr<FakeBackend> rack =
      std::make_shared<FakeBackend>("rack", "iface");
  PhAudioInputBridge bridge;
  PhNullAudioDevice *output = nullptr;
  PhNullAudioDevice *input = nullptr;

  explicit Harness(int firstChannel = 0, int channels = 1) {
    rack->hardwareChannels = kInputs;
    server.registerBackend(desk);
    server.registerBackend(rack);
    server.setOutputDeviceId("desk:out");
    output = desk->last;
    server.setInputDevices({{"mic", "rack:iface"}});
    bridge.open(server, "mic", firstChannel, channels);
    input = rack->last;
  }

  ~Harness() { bridge.close(); }

  // Capture `frames` in which channel c carries `value * (c + 1)`.
  void capture(int frames, float value) {
    auto &buffer = input->buffer();
    buffer.resize(static_cast<size_t>(frames) * kInputs);
    for (size_t i = 0; i < buffer.size(); ++i)
      buffer[i] = value * static_cast<float>(i % kInputs + 1);
    input->pump(frames);
  }

  void play(int frames) { output->pump(frames); }
};

} // namespace

TEST(PhAudioInputBridgeTest, CapturedAudioReachesTheOutputMix) {
  Harness h;
  ASSERT_NE(h.output, nullptr);
  ASSERT_NE(h.input, nullptr);
  ASSERT_TRUE(h.bridge.isOpen());

  h.play(64);
  EXPECT_FLOAT_EQ(h.output->buffer()[0], 0.0f)
      << "nothing captured yet, so silence rather than noise";

  // Less than the target buffered: still silent, because the bridge fills to
  // its target before it starts, rather than starting underrun.
  h.capture(512, 0.5f);
  EXPECT_GT(h.bridge.latency(), 0.0);
  h.play(64);
  EXPECT_FLOAT_EQ(h.output->buffer()[0], 0.0f)
      << "a half-filled ring has not primed yet";

  h.capture(2048, 0.5f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.5f, 1e-4)
      << "what went into the capture device comes out of the mix";
  EXPECT_NEAR(h.output->buffer()[1], 0.5f, 1e-4)
      << "a one-channel input is heard on both speakers";
}

// "The vocal microphone is input 3 of the interface."
TEST(PhAudioInputBridgeTest, AnInputIsSomeOfItsDevicesChannels) {
  Harness h(/*firstChannel*/ 2, /*channels*/ 2);
  h.capture(4096, 0.1f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.3f, 1e-4) << "the device's third";
  EXPECT_NEAR(h.output->buffer()[1], 0.4f, 1e-4) << "and its fourth";
}

TEST(PhAudioInputBridgeTest, ChannelsTheDeviceDoesNotHaveAreSilent) {
  Harness h(/*firstChannel*/ 3, /*channels*/ 2);
  h.capture(4096, 0.1f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.4f, 1e-4);
  EXPECT_NEAR(h.output->buffer()[1], 0.0f, 1e-4)
      << "not somebody else's channel, and not a read past the block";
}

TEST(PhAudioInputBridgeTest, LatencySettlesOnTheTarget) {
  Harness h;
  h.bridge.setTargetLatency(0.02);

  // Both sides running at the same rate: the ring parks near the target and
  // the correction stays idle.
  for (int i = 0; i < 100; ++i) {
    h.capture(256, 0.25f);
    h.play(256);
  }

  EXPECT_NEAR(h.bridge.latency(), 0.02, 0.01);
  EXPECT_NEAR(h.bridge.readRatio(), 1.0, 0.006);
  EXPECT_EQ(h.bridge.overrunFrames(), 0u);
}

TEST(PhAudioInputBridgeTest, DriftIsCorrectedRatherThanAllowedToBurst) {
  Harness h;
  h.bridge.setTargetLatency(0.02);

  // An input clock running fast: 260 frames arrive for every 256 consumed.
  // Uncorrected this fills the ring until it overflows; the bridge answers by
  // reading slightly faster.
  for (int i = 0; i < 400; ++i) {
    h.capture(260, 0.25f);
    h.play(256);
  }

  EXPECT_GT(h.bridge.readRatio(), 1.0) << "reading faster to catch up";
  EXPECT_EQ(h.bridge.overrunFrames(), 0u) << "the ring never overflowed";
  EXPECT_LT(h.bridge.latency(), 0.25) << "and latency stayed bounded";

  // The other direction: a slow input drains the ring, so the bridge reads
  // slower instead of running dry.
  Harness slow;
  slow.bridge.setTargetLatency(0.02);
  for (int i = 0; i < 400; ++i) {
    slow.capture(252, 0.25f);
    slow.play(256);
  }
  EXPECT_LT(slow.bridge.readRatio(), 1.0) << "reading slower to hold on";
}

TEST(PhAudioInputBridgeTest, UnderrunProducesSilenceNotStaleAudio) {
  Harness h;
  h.capture(128, 1.0f);

  // Drain far past what was captured.
  for (int i = 0; i < 8; ++i)
    h.play(128);

  const auto &buffer = h.output->buffer();
  EXPECT_FLOAT_EQ(buffer[buffer.size() - 1], 0.0f)
      << "an empty ring is silence, not the last frame repeated";
}

TEST(PhAudioInputBridgeTest, ClosingUnregistersFromTheMix) {
  Harness h;
  h.capture(2048, 0.5f); // past the prefill target
  h.play(64);
  ASSERT_NEAR(h.output->buffer()[0], 0.5f, 1e-4);

  h.bridge.close();
  EXPECT_FALSE(h.bridge.isOpen());

  h.play(64);
  EXPECT_FLOAT_EQ(h.output->buffer()[0], 0.0f);
  EXPECT_FALSE(h.server.getInput("mic").open)
      << "a device nobody listens to is not held";
}

// ── One stream per device ───────────────────────────────────────────────────

// Two inputs that are two channels of one interface. A host that gives a
// device to one client at a time would refuse a second stream.
TEST(PhAudioInputBridgeTest, TwoInputsOnOneDeviceShareOneStream) {
  Harness h(/*firstChannel*/ 0, /*channels*/ 1);
  h.server.setInputDevices({{"mic", "rack:iface"}, {"guitar", "rack:iface"}});
  const int opens = h.rack->opens;

  PhAudioInputBridge guitar;
  guitar.open(h.server, "guitar", /*firstChannel*/ 1, 1);
  EXPECT_EQ(h.rack->opens, opens) << "the device was already open";

  h.capture(4096, 0.1f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.1f + 0.2f, 1e-4)
      << "both are heard, each its own channel of the one block";

  // Closing one leaves the other listening to the same stream.
  guitar.close();
  h.capture(4096, 0.1f);
  h.play(4096); // what both had queued
  h.capture(4096, 0.1f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.1f, 1e-4);
  EXPECT_TRUE(h.server.getInput("mic").open);
}

TEST(PhAudioInputBridgeTest, AnInputThisMachineSaidNothingAboutIsTheDefault) {
  Harness h;
  const int opens = h.desk->opens;
  PhAudioInputBridge other;
  other.open(h.server, "an input nobody patched");
  EXPECT_EQ(h.desk->opens, opens + 1)
      << "the first backend's default recording device";
  EXPECT_TRUE(h.server.getInput("an input nobody patched").open);
  other.close();
}

// The default microphone standing in for an interface's input would put a
// signal nobody chose into the mix.
TEST(PhAudioInputBridgeTest, ANamedDeviceThatIsNotThereIsNotReplaced) {
  Harness h;
  h.server.setInputDevices({{"mic", "rack:left at the venue"}});
  const int deskOpens = h.desk->opens;

  EXPECT_FALSE(h.server.getInput("mic").open);
  EXPECT_EQ(h.desk->opens, deskOpens) << "and no other device was opened";
  h.play(64);
  EXPECT_FLOAT_EQ(h.output->buffer()[0], 0.0f);

  // It is taken up when it is attached.
  h.rack->attach("left at the venue");
  h.server.checkDevices();
  EXPECT_TRUE(h.server.getInput("mic").open);
}

// The listener names an input, not a device: telling this machine the input is
// somewhere else moves it there without the listener doing anything.
TEST(PhAudioInputBridgeTest, RepatchingAnInputMovesWhoIsListening) {
  Harness h;
  h.rack->attach("second");
  h.server.setInputDevices({{"mic", "rack:second"}});
  EXPECT_EQ(h.server.getInput("mic").device, "second");

  h.input = h.rack->last; // the device that was just opened
  h.capture(4096, 0.5f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.5f, 1e-4);
}

TEST(PhAudioInputBridgeTest, AnUnpluggedInputIsTakenUpAgainWhenItReturns) {
  Harness h;
  h.rack->detach("iface");
  h.server.checkDevices();
  EXPECT_FALSE(h.server.getInput("mic").open);
  EXPECT_TRUE(h.server.getInput("mic").listening)
      << "the bridge is still asking for it";

  h.rack->attach("iface");
  h.server.checkDevices();
  ASSERT_TRUE(h.server.getInput("mic").open);
  h.input = h.rack->last;
  h.capture(4096, 0.5f);
  h.play(4096);
  h.capture(4096, 0.5f);
  h.play(64);
  EXPECT_NEAR(h.output->buffer()[0], 0.5f, 1e-4);
}

TEST(PhAudioInputBridgeTest, ADevicesInputLevelsAreItsOwnChannels) {
  Harness h;
  h.capture(256, 0.1f);
  const std::vector<float> levels = h.server.getInputLevels("mic");
  ASSERT_EQ(levels.size(), static_cast<size_t>(Harness::kInputs));
  for (int c = 0; c < Harness::kInputs; ++c)
    EXPECT_NEAR(levels[static_cast<size_t>(c)], 0.1f * (c + 1), 1e-4f);
  EXPECT_TRUE(h.server.getInputLevels("no such input").empty() ||
              !h.server.getInput("no such input").open);
}
