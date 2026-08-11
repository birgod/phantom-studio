// The signal-rate layer: the processor contract, the flattened chain, and the
// handover that publishes one to the audio thread without a lock.

#include <PhAudioChain.hpp>
#include <PhAudioHandover.hpp>
#include <PhAudioProcessor.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <thread>
#include <vector>

namespace {

// Scales every sample. Enough to prove order and in/out separation.
class GainProcessor : public PhAudioProcessor {
private:
  float _gain;

public:
  explicit GainProcessor(float gain) : _gain(gain) {}

  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = block.input[c][f] * _gain;
  }
};

// Writes the channel index, so a test can tell channels apart after planar
// round-tripping.
class ChannelStampProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.channels; ++c)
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
    for (int c = 0; c < block.channels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = block.input[c][f];
  }
};

PhAudioProcessSetup setupOf(int channels, int blockSize) {
  PhAudioProcessSetup setup;
  setup.channels = channels;
  setup.blockSize = blockSize;
  return setup;
}

} // namespace

TEST(PhAudioChainTest, ProcessorsRunInOrder) {
  PhAudioChain chain;
  chain.add(std::make_unique<GainProcessor>(2.0f));
  chain.add(std::make_unique<GainProcessor>(3.0f));
  chain.prepare(setupOf(2, 64));
  EXPECT_EQ(chain.size(), 2u);

  std::vector<float> io(8 * 2, 1.0f);
  chain.processInterleaved(io.data(), 2, 8);

  for (float v : io)
    EXPECT_FLOAT_EQ(v, 6.0f) << "each processor read what the last one wrote";
}

TEST(PhAudioChainTest, PlanarRoundTripKeepsChannelsApart) {
  PhAudioChain chain;
  chain.add(std::make_unique<ChannelStampProcessor>());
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
  chain.add(std::move(probe));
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
  chain.add(std::make_unique<GainProcessor>(2.0f));
  chain.prepare(setupOf(2, 64));

  // Six channels through a chain with two channels' worth of buffers would
  // write past them; leaving the audio untouched is the only safe answer.
  std::vector<float> io(4 * 6, 1.0f);
  chain.processInterleaved(io.data(), 6, 4);
  for (float v : io)
    EXPECT_FLOAT_EQ(v, 1.0f);
}

TEST(PhAudioChainTest, AnEmptyChainIsAPassThrough) {
  PhAudioChain chain;
  chain.prepare(setupOf(2, 64));

  std::vector<float> io{0.1f, 0.2f, 0.3f, 0.4f};
  chain.processInterleaved(io.data(), 2, 2);
  EXPECT_FLOAT_EQ(io[0], 0.1f);
  EXPECT_FLOAT_EQ(io[3], 0.4f);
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
