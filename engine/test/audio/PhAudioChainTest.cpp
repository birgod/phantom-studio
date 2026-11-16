// The signal-rate layer: the processor contract, the bus program a graph
// compiles to, and the handover that publishes one to the audio thread.

#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioHandover.hpp>
#include <audio/dsp/PhAudioProcessor.hpp>

#include <algorithm>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Scales every sample. Enough to prove order and in/out separation.
class GainProcessor : public PhAudioProcessor {
private:
  float _gain;

public:
  explicit GainProcessor(float gain) : _gain(gain) {}

  void process(const PhAudioProcessBlock &block) override {
    const int channels = std::min(block.inputChannels, block.outputChannels);
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = block.input[c][f] * _gain;
  }
};

// Writes a constant, ignoring its input: what a source does.
class ToneProcessor : public PhAudioProcessor {
private:
  float _value;

public:
  explicit ToneProcessor(float value) : _value(value) {}

  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = _value;
  }
};

// Writes the channel index, so a test can tell channels apart after planar
// round-tripping.
class ChannelStampProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = static_cast<float>(c);
  }
};

// Records the block sizes it was handed.
class BlockSizeProbe : public PhAudioProcessor {
public:
  std::vector<int> seen;
  int preparedBlockSize = 0;

  void prepare(const PhAudioProcessSetup &setup) override {
    preparedBlockSize = setup.blockSize;
  }
  void process(const PhAudioProcessBlock &block) override {
    seen.push_back(block.frames);
    const int channels = std::min(block.inputChannels, block.outputChannels);
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = block.input[c][f];
  }
};

PhAudioProcessSetup setupOf(int channels, int blockSize) {
  PhAudioProcessSetup setup;
  setup.inputChannels = channels;
  setup.outputChannels = channels;
  setup.blockSize = blockSize;
  return setup;
}

} // namespace

TEST(PhAudioChainTest, StepsRunInOrderOverBuses) {
  PhAudioChain chain;
  const int in = chain.addBuffer(2);
  const int mid = chain.addBuffer(2);
  const int out = chain.addBuffer(2);
  chain.setInputBuffer(in);
  chain.addProcess(std::make_unique<GainProcessor>(2.0f), in, mid);
  chain.addProcess(std::make_unique<GainProcessor>(3.0f), mid, out);
  chain.setOutputBuffer(out);
  chain.prepare(setupOf(2, 64));

  EXPECT_EQ(chain.bufferCount(), 3);
  EXPECT_EQ(chain.stepCount(), 2u);

  std::vector<float> io(8 * 2, 1.0f);
  chain.processInterleaved(io.data(), 2, 8);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 6.0f) << "each step read what the last one wrote";
}

TEST(PhAudioChainTest, OneBusFeedingTwoStepsIsFanOut) {
  PhAudioChain chain;
  const int in = chain.addBuffer(2);
  const int a = chain.addBuffer(2);
  const int b = chain.addBuffer(2);
  const int sum = chain.addBuffer(2);
  chain.setInputBuffer(in);
  // Both read the same bus. Nothing writes it in between, so both see the
  // signal that arrived -- which is all fan-out has to mean.
  chain.addProcess(std::make_unique<GainProcessor>(2.0f), in, a);
  chain.addProcess(std::make_unique<GainProcessor>(5.0f), in, b);
  chain.addClear(sum);
  chain.addSum(a, sum);
  chain.addSum(b, sum);
  chain.setOutputBuffer(sum);
  chain.prepare(setupOf(2, 64));

  std::vector<float> io(4 * 2, 1.0f);
  chain.processInterleaved(io.data(), 2, 4);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 7.0f) << "2x and 5x of the same input, summed";
}

TEST(PhAudioChainTest, ASummingBusIsClearedEachBlock) {
  PhAudioChain chain;
  const int tone = chain.addBuffer(1);
  const int sum = chain.addBuffer(1);
  chain.addProcess(std::make_unique<ToneProcessor>(0.25f), chain.addBuffer(1),
                   tone);
  chain.addClear(sum);
  chain.addSum(tone, sum);
  chain.setOutputBuffer(sum);
  chain.prepare(setupOf(1, 4));

  std::vector<float> io(4, 0.0f);
  for (int pass = 0; pass < 3; ++pass) {
    chain.processInterleaved(io.data(), 1, 4);
    for (float v : io)
      EXPECT_FLOAT_EQ(v, 0.25f) << "pass " << pass << " must not accumulate";
  }
}

TEST(PhAudioChainTest, PlanarRoundTripKeepsChannelsApart) {
  PhAudioChain chain;
  const int in = chain.addBuffer(4);
  const int out = chain.addBuffer(4);
  chain.setInputBuffer(in);
  chain.addProcess(std::make_unique<ChannelStampProcessor>(), in, out);
  chain.setOutputBuffer(out);
  chain.prepare(setupOf(4, 64));

  std::vector<float> io(3 * 4, -1.0f);
  chain.processInterleaved(io.data(), 4, 3);
  for (int f = 0; f < 3; ++f)
    for (int c = 0; c < 4; ++c)
      EXPECT_FLOAT_EQ(io[f * 4 + c], static_cast<float>(c))
          << "frame " << f << " channel " << c;
}

TEST(PhAudioChainTest, LongBlocksAreSplitToTheProcessorsBlockSize) {
  auto probe = std::make_unique<BlockSizeProbe>();
  BlockSizeProbe *seen = probe.get();

  PhAudioChain chain;
  const int in = chain.addBuffer(2);
  const int out = chain.addBuffer(2);
  chain.setInputBuffer(in);
  chain.addProcess(std::move(probe), in, out);
  chain.setOutputBuffer(out);
  chain.prepare(setupOf(2, 64));
  EXPECT_EQ(seen->preparedBlockSize, 64);

  std::vector<float> io(150 * 2, 0.5f);
  chain.processInterleaved(io.data(), 2, 150);

  ASSERT_EQ(seen->seen.size(), 3u);
  EXPECT_EQ(seen->seen[0], 64);
  EXPECT_EQ(seen->seen[1], 64);
  EXPECT_EQ(seen->seen[2], 22) << "the tail is short, never oversized";
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 0.5f) << "a pass-through chain changes nothing";
}

TEST(PhAudioChainTest, AWidthItWasNotPreparedForIsRefused) {
  PhAudioChain chain;
  const int in = chain.addBuffer(2);
  const int out = chain.addBuffer(2);
  chain.setInputBuffer(in);
  chain.addProcess(std::make_unique<GainProcessor>(2.0f), in, out);
  chain.setOutputBuffer(out);
  chain.prepare(setupOf(2, 64));

  // Six channels through buses sized for two would write past them; leaving
  // the audio untouched is the only safe answer.
  std::vector<float> io(4 * 6, 1.0f);
  chain.processInterleaved(io.data(), 6, 4);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 1.0f);
}

TEST(PhAudioChainTest, AnEmptyProgramIsAPassThrough) {
  PhAudioChain chain;
  chain.prepare(setupOf(2, 64));

  std::vector<float> io{0.1f, 0.2f, 0.3f, 0.4f};
  chain.processInterleaved(io.data(), 2, 2);
  EXPECT_FLOAT_EQ(io[0], 0.1f);
  EXPECT_FLOAT_EQ(io[3], 0.4f);
}

TEST(PhAudioChainTest, AStepReadingAndWritingOneBusIsRefused) {
  PhAudioChain chain;
  const int bus = chain.addBuffer(2);
  chain.addProcess(std::make_unique<GainProcessor>(2.0f), bus, bus);
  EXPECT_EQ(chain.stepCount(), 0u)
      << "reading while writing the same memory only fails on some inputs";
}

// ── Handover ────────────────────────────────────────────────────────────────

namespace {
struct Counted {
  static inline int live = 0;
  int value;
  explicit Counted(int v) : value(v) { ++live; }
  ~Counted() { --live; }
};
} // namespace

TEST(PhAudioHandoverTest, NothingIsCurrentUntilSomethingIsPublished) {
  Counted::live = 0;
  {
    PhAudioHandover<Counted> handover;
    EXPECT_EQ(handover.acquire(), nullptr);
    EXPECT_FALSE(handover.hasPending());

    handover.publish(std::make_unique<Counted>(1));
    EXPECT_TRUE(handover.hasPending());

    Counted *current = handover.acquire();
    ASSERT_NE(current, nullptr);
    EXPECT_EQ(current->value, 1);
    EXPECT_FALSE(handover.hasPending()) << "taken, not copied";
  }
  EXPECT_EQ(Counted::live, 0) << "the handover owns what it holds";
}

TEST(PhAudioHandoverTest, TheOldValueGoesBackToTheThreadThatCanFreeIt) {
  Counted::live = 0;
  PhAudioHandover<Counted> handover;

  handover.publish(std::make_unique<Counted>(1));
  handover.acquire();
  handover.publish(std::make_unique<Counted>(2));

  EXPECT_EQ(handover.acquire()->value, 2);
  EXPECT_EQ(Counted::live, 2) << "the audio thread swapped but freed nothing";

  handover.collect();
  EXPECT_EQ(Counted::live, 2)
      << "the old one is still held by the audio side at this point";

  // It is handed back at the start of the next block, not during the swap:
  // the audio thread does one atomic store, not a handshake.
  handover.acquire();
  handover.collect();
  EXPECT_EQ(Counted::live, 1) << "the control thread is where memory is freed";
}

TEST(PhAudioHandoverTest, PublishingTwiceBeforeAnAcquireLosesNothing) {
  Counted::live = 0;
  {
    PhAudioHandover<Counted> handover;
    handover.publish(std::make_unique<Counted>(1));
    handover.publish(std::make_unique<Counted>(2));
    handover.publish(std::make_unique<Counted>(3));

    // Only the newest is ever seen; the ones the audio thread never looked at
    // are destroyed by the thread that made them.
    EXPECT_EQ(Counted::live, 1);
    EXPECT_EQ(handover.acquire()->value, 3);
  }
  EXPECT_EQ(Counted::live, 0);
}

TEST(PhAudioHandoverTest, SurvivesAThreadPublishingWhileAnotherAcquires) {
  Counted::live = 0;
  PhAudioHandover<Counted> handover;
  handover.publish(std::make_unique<Counted>(0));

  std::atomic<bool> stop{false};
  std::thread audio([&] {
    // Stands in for the device callback: only ever exchanges pointers.
    while (!stop.load(std::memory_order_relaxed)) {
      Counted *current = handover.acquire();
      if (current)
        (void)current->value;
    }
  });

  for (int i = 1; i <= 2000; ++i) {
    handover.publish(std::make_unique<Counted>(i));
    handover.collect();
  }
  stop.store(true, std::memory_order_relaxed);
  audio.join();

  handover.collect();
  // Whatever is left is bounded: what is current, at most one in flight
  // towards retirement, and at most one pending.
  EXPECT_LE(Counted::live, 3);
  EXPECT_GE(Counted::live, 1);
}
