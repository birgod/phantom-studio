// Parameters that move without a rebuild, and placing a source among speakers.

#include <audio/dsp/PhAudioParameters.hpp>
#include <audio/dsp/PhAudioSpatializer.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Renders one block of a constant signal through a source processor and
// returns the peak of each output channel.
std::vector<float> render(PhAudioProcessor &processor, int outputChannels,
                          int frames) {
  std::vector<std::vector<float>> inStore(1, std::vector<float>(frames, 1.0f));
  std::vector<std::vector<float>> outStore(outputChannels,
                                           std::vector<float>(frames, 0.0f));
  std::vector<const float *> in{inStore[0].data()};
  std::vector<float *> out;
  for (auto &channel : outStore)
    out.push_back(channel.data());

  PhAudioProcessBlock block;
  block.input = in.data();
  block.output = out.data();
  block.inputChannels = 1;
  block.outputChannels = outputChannels;
  block.frames = frames;
  processor.process(block);

  std::vector<float> peaks;
  for (auto &channel : outStore)
    peaks.push_back(*std::max_element(channel.begin(), channel.end()));
  return peaks;
}

// The processor ramps, so a long enough block reaches the steady state.
std::vector<float> settled(PhAudioProcessor &processor, int outputChannels) {
  render(processor, outputChannels, 4096);
  return render(processor, outputChannels, 4096);
}

PhAudioProcessSetup setupFor(int outputChannels) {
  PhAudioProcessSetup setup;
  setup.inputChannels = 1;
  setup.outputChannels = outputChannels;
  setup.blockSize = 4096;
  return setup;
}

} // namespace

// ── Parameters ──────────────────────────────────────────────────────────────

TEST(PhAudioParametersTest, TheNewestPublishIsWhatIsRead) {
  PhAudioParameters params(2);
  EXPECT_EQ(params.count(), 2u);

  float got[2] = {9.0f, 9.0f};
  ASSERT_TRUE(params.read(got, 2));
  EXPECT_FLOAT_EQ(got[0], 0.0f) << "unset is zero, not garbage";

  const float first[2] = {1.0f, 2.0f};
  params.publish(first, 2);
  ASSERT_TRUE(params.read(got, 2));
  EXPECT_FLOAT_EQ(got[0], 1.0f);
  EXPECT_FLOAT_EQ(got[1], 2.0f);

  const float second[2] = {3.0f, 4.0f};
  params.publish(second, 2);
  ASSERT_TRUE(params.read(got, 2));
  EXPECT_FLOAT_EQ(got[0], 3.0f);
  EXPECT_FLOAT_EQ(got[1], 4.0f);
}

TEST(PhAudioParametersTest, AReaderNeverSeesHalfOfOneEditAndHalfOfTheNext) {
  // Values that must agree: a filter's frequency and its Q, or a position's
  // three numbers. Seeing them from different edits is a coefficient set that
  // was never asked for.
  PhAudioParameters params(4);
  std::atomic<bool> stop{false};
  std::atomic<int> torn{0};

  std::thread audio([&] {
    float values[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    while (!stop.load(std::memory_order_relaxed)) {
      // A failed read leaves the previous set in place, which is still four
      // numbers from one edit -- that is the guarantee, not that every read
      // succeeds.
      params.read(values, 4);
      const float head = values[0];
      for (int i = 1; i < 4; ++i)
        if (values[i] != head)
          torn.fetch_add(1, std::memory_order_relaxed);
    }
  });

  for (int i = 1; i <= 20000; ++i) {
    const float v = static_cast<float>(i);
    const float all[4] = {v, v, v, v};
    params.publish(all, 4);
  }
  stop.store(true, std::memory_order_relaxed);
  audio.join();

  EXPECT_EQ(torn.load(), 0);
}

// ── Speaker layouts ─────────────────────────────────────────────────────────

TEST(PhAudioSpatializerTest, DefaultLayoutsCoverTheChannelCount) {
  EXPECT_EQ(phDefaultSpeakerLayout(1).channels(), 1);
  EXPECT_FLOAT_EQ(phDefaultSpeakerLayout(1).azimuths[0], 0.0f);

  const PhAudioSpeakerLayout stereo = phDefaultSpeakerLayout(2);
  ASSERT_EQ(stereo.channels(), 2);
  EXPECT_LT(stereo.azimuths[0], 0.0f) << "left of centre";
  EXPECT_GT(stereo.azimuths[1], 0.0f) << "right of centre";

  // A rig is a ring until someone measures the real one.
  const PhAudioSpeakerLayout eight = phDefaultSpeakerLayout(8);
  ASSERT_EQ(eight.channels(), 8);
  EXPECT_NEAR(eight.azimuths[2], kPi / 2.0f, 1e-5f);
}

// ── Panning ─────────────────────────────────────────────────────────────────

TEST(PhAudioSpatializerTest, ASourceStraightAheadIsEvenAcrossThePair) {
  auto spatializer = phCreatePanningSpatializer();
  auto processor =
      spatializer->createSourceProcessor(phDefaultSpeakerLayout(2));
  processor->prepare(setupFor(2));

  PhAudioParameters params(PhSpatialParamCount);
  // Nothing to read here: the processor takes its parameters from the block,
  // so the test fills them the way the node would.
  float values[PhSpatialParamCount] = {};
  values[PhSpatialParamDistance] = 1.0f;
  values[PhSpatialParamGain] = 1.0f;
  params.publish(values, PhSpatialParamCount);
  float snapshot[PhSpatialParamCount];
  ASSERT_TRUE(params.read(snapshot, PhSpatialParamCount));

  // Straight ahead is equally far from both speakers.
  std::vector<std::vector<float>> outStore(2, std::vector<float>(4096, 0.0f));
  std::vector<const float *> in;
  std::vector<float> ones(4096, 1.0f);
  in.push_back(ones.data());
  std::vector<float *> out{outStore[0].data(), outStore[1].data()};

  PhAudioProcessBlock block;
  block.input = in.data();
  block.output = out.data();
  block.inputChannels = 1;
  block.outputChannels = 2;
  block.frames = 4096;
  block.params = snapshot;
  processor->process(block);
  processor->process(block);

  EXPECT_NEAR(outStore[0][4095], outStore[1][4095], 1e-3f);
  EXPECT_GT(outStore[0][4095], 0.5f) << "and audible in both";
}

TEST(PhAudioSpatializerTest, MovingASourceMovesItBetweenSpeakers) {
  auto spatializer = phCreatePanningSpatializer();
  auto processor =
      spatializer->createSourceProcessor(phDefaultSpeakerLayout(8));
  processor->prepare(setupFor(8));

  const auto peaksAt = [&](float azimuth) {
    PhAudioParameters params(PhSpatialParamCount);
    float values[PhSpatialParamCount] = {};
    values[PhSpatialParamAzimuth] = azimuth;
    values[PhSpatialParamDistance] = 1.0f;
    values[PhSpatialParamGain] = 1.0f;
    params.publish(values, PhSpatialParamCount);
    float snapshot[PhSpatialParamCount];
    EXPECT_TRUE(params.read(snapshot, PhSpatialParamCount));

    std::vector<std::vector<float>> outStore(8, std::vector<float>(4096, 0.0f));
    std::vector<float> ones(4096, 1.0f);
    std::vector<const float *> in{ones.data()};
    std::vector<float *> out;
    for (auto &channel : outStore)
      out.push_back(channel.data());

    PhAudioProcessBlock block;
    block.input = in.data();
    block.output = out.data();
    block.inputChannels = 1;
    block.outputChannels = 8;
    block.frames = 4096;
    block.params = snapshot;
    processor->process(block);
    processor->process(block);

    std::vector<float> peaks;
    for (auto &channel : outStore)
      peaks.push_back(std::abs(channel[4095]));
    return peaks;
  };

  // Speaker 0 is straight ahead on an eight-speaker ring.
  const std::vector<float> ahead = peaksAt(0.0f);
  EXPECT_GT(ahead[0], 0.9f);
  EXPECT_LT(ahead[4], 0.01f) << "and nothing behind";

  // A quarter turn is speaker 2.
  const std::vector<float> right = peaksAt(kPi / 2.0f);
  EXPECT_GT(right[2], 0.9f);
  EXPECT_LT(right[0], 0.01f) << "it left the front when it moved";
}

TEST(PhAudioSpatializerTest, DistanceAttenuatesButNeverDividesByZero) {
  auto spatializer = phCreatePanningSpatializer();
  auto processor =
      spatializer->createSourceProcessor(phDefaultSpeakerLayout(1));
  processor->prepare(setupFor(1));

  const auto levelAt = [&](float distance) {
    PhAudioParameters params(PhSpatialParamCount);
    float values[PhSpatialParamCount] = {};
    values[PhSpatialParamDistance] = distance;
    values[PhSpatialParamGain] = 1.0f;
    params.publish(values, PhSpatialParamCount);
    float snapshot[PhSpatialParamCount];
    EXPECT_TRUE(params.read(snapshot, PhSpatialParamCount));

    std::vector<float> ones(4096, 1.0f);
    std::vector<float> outStore(4096, 0.0f);
    std::vector<const float *> in{ones.data()};
    std::vector<float *> out{outStore.data()};

    PhAudioProcessBlock block;
    block.input = in.data();
    block.output = out.data();
    block.inputChannels = 1;
    block.outputChannels = 1;
    block.frames = 4096;
    block.params = snapshot;
    processor->process(block);
    processor->process(block);
    return outStore[4095];
  };

  EXPECT_NEAR(levelAt(1.0f), 1.0f, 0.01f);
  EXPECT_NEAR(levelAt(4.0f), 0.25f, 0.01f);
  // Closer than a metre does not keep getting louder: the roof stays on.
  EXPECT_NEAR(levelAt(0.0f), 1.0f, 0.01f);
}
