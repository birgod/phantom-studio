// Input reaching the output without native duplex.
//
// Both devices are null ones, so the test plays the part of two crystals: it
// decides how many frames each side gets and can therefore make them disagree
// on purpose, which is the whole thing the bridge exists to survive.

#include <PhAudioInputBridge.hpp>
#include <PhAudioServer.hpp>
#include <PhNullAudioBackend.hpp>
#include <gtest/gtest.h>
#include <memory>

namespace {

struct Harness {
  PhAudioServer server;
  PhAudioInputBridge bridge;
  PhNullAudioDevice *output = nullptr;
  PhNullAudioDevice *input = nullptr;

  Harness() {
    // Only the null backend, and both ends named on it: every backend is
    // live, so an unnamed capture device would be the machine's real
    // microphone.
    const std::string null =
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName);
    server.registerBackend(std::make_shared<PhNullAudioBackend>());
    server.setOutputDeviceId(null);
    output = static_cast<PhNullAudioDevice *>(server.getOutputDevice());
    bridge.open(server, null);
    input = static_cast<PhNullAudioDevice *>(bridge.getInputDevice());
  }

  ~Harness() {
    bridge.close();
    server.finalize();
  }

  // Capture `frames` of a constant signal.
  void capture(int frames, float value) {
    input->buffer().assign(static_cast<size_t>(frames) * server.channels(),
                           value);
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
  EXPECT_FLOAT_EQ(h.output->buffer()[0], 0.0f)
      << "a closed bridge is gone from the mix, not just quiet";
}
