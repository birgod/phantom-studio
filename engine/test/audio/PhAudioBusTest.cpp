#include "audio/device/PhAudioBus.hpp"

#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhAudioSource.hpp"
#include "audio/device/PhAudioStem.hpp"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Buses exist so a mix can be sent somewhere without being heard, and so the
// mixer can run with no playback device at all -- an output with its own
// hardware clock asks for audio on that clock, and there may be no callback to
// ask from.
//
// Everything here renders offline through renderMix(), which is the same code
// the device callback runs. That is the point: if the mixer needed a device,
// none of this could be written.
namespace {

// Emits a constant value, so a sum is readable by inspection.
class ConstantSource : public PhAudioSource {
public:
  explicit ConstantSource(float value) : _value(value) {}

  int read(float *out, int frames, int channels) override {
    for (int i = 0; i < frames * channels; ++i)
      out[i] = _value;
    _reads++;
    return frames;
  }

  int reads() const { return _reads; }

private:
  float _value = 0.0f;
  int _reads = 0;
};

class PhAudioBusTest : public ::testing::Test {
protected:
  PhAudioServer server;
  static constexpr int kFrames = 64;

  // One block of the master mix.
  std::vector<float> render(int channels = 2) {
    std::vector<float> out(static_cast<size_t>(kFrames) * channels, 0.0f);
    server.renderMix(out.data(), kFrames, channels);
    return out;
  }
};

} // namespace

// The mixer runs without a device open. Without this the rest cannot be tested
// at all, which is exactly the coupling P3 removed.
TEST_F(PhAudioBusTest, MixRendersWithNoDeviceOpen) {
  ASSERT_FALSE(server.isDeviceOpen());
  ConstantSource source(0.25f);
  server.addSource(&source);

  const std::vector<float> out = render();
  EXPECT_NEAR(out[0], 0.25f, 1e-5f);
  EXPECT_NEAR(out.back(), 0.25f, 1e-5f);
  EXPECT_GT(source.reads(), 0);

  server.removeSource(&source);
}

// The master bus is not optional and is where a source goes when nobody said
// otherwise.
TEST_F(PhAudioBusTest, MasterBusAlwaysExists) {
  ASSERT_NE(server.masterBus(), nullptr);
  EXPECT_EQ(server.masterBus()->name(), "Master");
  EXPECT_EQ(server.busNames().size(), 1u);
  server.removeBus("Master");
  EXPECT_NE(server.masterBus(), nullptr) << "the master mix cannot be removed";
}

// A bus that does not go to master is silent on the speakers -- which is the
// whole point of having one.
TEST_F(PhAudioBusTest, BusOutsideMasterIsNotHeard) {
  ConstantSource heard(0.25f);
  ConstantSource unheard(0.5f);
  server.addSource(&heard);
  PhAudioBus *stream = server.bus("Stream");
  ASSERT_NE(stream, nullptr);
  stream->setToMaster(false);
  server.addSource(&unheard, "Stream");

  const std::vector<float> out = render();
  EXPECT_NEAR(out[0], 0.25f, 1e-5f) << "only the master source is audible";

  stream->setToMaster(true);
  server.busChanged();
  const std::vector<float> both = render();
  EXPECT_NEAR(both[0], 0.75f, 1e-5f) << "and it sums in once routed";

  server.removeSource(&heard);
  server.removeSource(&unheard);
}

// A tap is how an output gets a mix. It sees the bus after its gain, and it
// sees it whether or not that bus reaches the speakers.
TEST_F(PhAudioBusTest, TapReceivesItsBusEvenWhenNotHeard) {
  ConstantSource source(0.5f);
  PhAudioBus *stream = server.bus("Stream");
  ASSERT_NE(stream, nullptr);
  stream->setToMaster(false);
  server.addSource(&source, "Stream");

  PhAudioTap tap(server.sampleRate(), server.channels());
  server.addTap(&tap, "Stream");

  const std::vector<float> out = render();
  EXPECT_NEAR(out[0], 0.0f, 1e-5f) << "not on the speakers";

  std::vector<float> pulled(static_cast<size_t>(kFrames) * server.channels(),
                            0.0f);
  const int got = tap.read(pulled.data(), kFrames);
  EXPECT_EQ(got, kFrames);
  EXPECT_NEAR(pulled[0], 0.5f, 1e-5f) << "but present at the tap";

  server.removeTap(&tap);
  server.removeSource(&source);
}

// Bus gain applies before anything downstream sees the mix.
TEST_F(PhAudioBusTest, BusGainAppliesToWhatLeavesTheBus) {
  ConstantSource source(0.4f);
  PhAudioBus *stream = server.bus("Stream");
  server.addSource(&source, "Stream");
  stream->setGain(0.5f);
  server.busChanged();

  const std::vector<float> out = render();
  EXPECT_NEAR(out[0], 0.2f, 1e-5f);

  server.removeSource(&source);
}

// A pull-based source consumed twice would be half heard in each place, so
// moving it to another bus must take it off the first.
TEST_F(PhAudioBusTest, SourceLivesOnExactlyOneBus) {
  ConstantSource source(0.25f);
  server.bus("Stream");
  server.addSource(&source);
  server.addSource(&source, "Stream");

  const std::vector<float> out = render();
  EXPECT_NEAR(out[0], 0.25f, 1e-5f) << "heard once, via Stream";
  EXPECT_EQ(source.reads(), 1) << "and read once per block";

  server.removeSource(&source);
}

// The mix is silent once a source is gone: removal has to reach the published
// snapshot, not just the control-side list.
TEST_F(PhAudioBusTest, RemovedSourceStopsBeingMixed) {
  ConstantSource source(0.5f);
  server.addSource(&source);
  ASSERT_NEAR(render()[0], 0.5f, 1e-5f);

  server.removeSource(&source);
  EXPECT_NEAR(render()[0], 0.0f, 1e-5f);
}

// The ring drops the oldest audio rather than blocking the thread that writes
// it: a stalled consumer must never become a dropout on the speakers.
TEST_F(PhAudioBusTest, TapOverrunDropsOldestNotNewest) {
  PhAudioTap tap(48000, 1, 0.001); // 48 frames of room
  std::vector<float> block(100, 0.0f);
  for (int i = 0; i < 100; ++i)
    block[i] = static_cast<float>(i);

  tap.write(block.data(), 100, 1);
  EXPECT_LE(tap.available(), 48);

  std::vector<float> out(48, -1.0f);
  const int got = tap.read(out.data(), 48);
  ASSERT_GT(got, 0);
  // What survived is the tail of what was written.
  EXPECT_NEAR(out[got - 1], 99.0f, 1e-5f);
}

// ── Named buses ─────────────────────────────────────────────────────────────

// A width that puts each channel's index in it, so a test can tell which
// channel it is reading and at what width the source was asked.
class ChannelIndexSource : public PhAudioSource {
public:
  int read(float *out, int frames, int channels) override {
    _asked = channels;
    for (int f = 0; f < frames; ++f)
      for (int c = 0; c < channels; ++c)
        out[f * channels + c] = 0.1f * static_cast<float>(c + 1);
    return frames;
  }
  int asked() const { return _asked; }

private:
  int _asked = 0;
};

// A name nobody declared is the master mix. Dropping the source instead -- what
// this used to do -- is silence with nothing to explain it.
TEST_F(PhAudioBusTest, ANameNoBusHasIsHeardOnTheMaster) {
  ConstantSource source(0.5f);
  server.addSource(&source, "Typo");
  EXPECT_NEAR(render()[0], 0.5f, 1e-5f);
  EXPECT_EQ(server.busNames().size(), 1u) << "and naming it made no bus";
  server.removeSource(&source);
}

// The scene loads before the project's buses are known, and a bus can be added
// while a source that names it is already playing.
TEST_F(PhAudioBusTest, ABusDeclaredLaterGetsTheSourcesThatNamedIt) {
  ConstantSource source(0.5f);
  server.addSource(&source, "Stream");
  ASSERT_NEAR(render()[0], 0.5f, 1e-5f) << "on the master until then";

  server.setBusLayout({{"Stream", 0, 1.0f, /*toMaster*/ false}});
  EXPECT_NEAR(render()[0], 0.0f, 1e-5f)
      << "nobody moved it; the name started meaning a bus";

  server.setBusLayout({});
  EXPECT_NEAR(render()[0], 0.5f, 1e-5f) << "and back when the bus is gone";
  server.removeSource(&source);
}

TEST_F(PhAudioBusTest, ATapFollowsItsBusNameToo) {
  ConstantSource stream(0.5f);
  ConstantSource desk(0.25f);
  server.addSource(&stream, "Stream");
  server.addSource(&desk);
  PhAudioTap tap(server.sampleRate(), 2);
  server.addTap(&tap, "Stream");

  std::vector<float> pulled(static_cast<size_t>(kFrames) * 2, 0.0f);
  render();
  ASSERT_EQ(tap.read(pulled.data(), kFrames), kFrames);
  EXPECT_NEAR(pulled[0], 0.75f, 1e-5f) << "the master mix, for want of a bus";

  server.setBusLayout({{"Stream", 0, 1.0f, false}});
  render();
  ASSERT_EQ(tap.read(pulled.data(), kFrames), kFrames);
  EXPECT_NEAR(pulled[0], 0.5f, 1e-5f) << "now only what is on that bus";

  server.removeTap(&tap);
  server.removeSource(&stream);
  server.removeSource(&desk);
}

TEST_F(PhAudioBusTest, ALayoutReplacesTheOneBeforeAndLeavesHandMadeBusesAlone) {
  server.bus("ByHand");
  server.setBusLayout({{"A", 0, 1.0f, true}, {"B", 0, 1.0f, true}});
  EXPECT_EQ(server.busNames(),
            (std::vector<std::string>{"Master", "ByHand", "A", "B"}));

  // The master mix is not a row, an unnamed row is one still being typed, and
  // a name can be given once.
  server.setBusLayout({{"B", 0, 0.5f, true},
                       {"Master", 6, 1.0f, true},
                       {"", 2, 1.0f, true},
                       {"B", 8, 1.0f, true}});
  EXPECT_EQ(server.busNames(),
            (std::vector<std::string>{"Master", "ByHand", "B"}));
  ASSERT_NE(server.findBus("B"), nullptr);
  EXPECT_FLOAT_EQ(server.findBus("B")->gain(), 0.5f);
  EXPECT_EQ(server.findBus("B")->channels(), 0)
      << "the first row of a name wins";
}

// ── Bus width ───────────────────────────────────────────────────────────────

TEST_F(PhAudioBusTest, ABusIsMixedAtItsOwnWidth) {
  ChannelIndexSource source;
  server.setBusLayout({{"Surround", 6, 1.0f, false}});
  server.addSource(&source, "Surround");
  EXPECT_EQ(server.busChannels("Surround"), 6);
  EXPECT_EQ(server.busChannels(""), server.channels());
  EXPECT_EQ(server.busChannels("Typo"), server.channels());

  PhAudioTap tap(server.sampleRate(), 6);
  server.addTap(&tap, "Surround");
  render(2);
  EXPECT_EQ(source.asked(), 6) << "its sources are read at the bus's width";

  std::vector<float> pulled(static_cast<size_t>(kFrames) * 6, 0.0f);
  ASSERT_EQ(tap.read(pulled.data(), kFrames), kFrames);
  for (int c = 0; c < 6; ++c)
    EXPECT_NEAR(pulled[static_cast<size_t>(c)], 0.1f * (c + 1), 1e-5f)
        << "channel " << c << " reaches the tap as it was mixed";

  server.removeTap(&tap);
  server.removeSource(&source);
}

TEST_F(PhAudioBusTest, AWideBusReachesANarrowMasterChannelForChannel) {
  ChannelIndexSource source;
  server.setBusLayout({{"Surround", 6, 1.0f, true}});
  server.addSource(&source, "Surround");

  const std::vector<float> out = render(2);
  EXPECT_NEAR(out[0], 0.1f, 1e-5f);
  EXPECT_NEAR(out[1], 0.2f, 1e-5f)
      << "its first two channels, not a fold-down of all six";
  server.removeSource(&source);
}

TEST_F(PhAudioBusTest, AMonoBusIsHeardOnEveryMasterChannel) {
  ConstantSource voice(0.3f);
  server.setBusLayout({{"Voice", 1, 1.0f, true}});
  server.addSource(&voice, "Voice");

  const std::vector<float> out = render(4);
  for (int c = 0; c < 4; ++c)
    EXPECT_NEAR(out[static_cast<size_t>(c)], 0.3f, 1e-5f) << "channel " << c;
  server.removeSource(&voice);
}

// A stream opened its tap at one width; the bus may be given another later.
TEST_F(PhAudioBusTest, ATapOfAnotherWidthTakesTheChannelsItHasRoomFor) {
  ChannelIndexSource source;
  server.setBusLayout({{"Surround", 6, 1.0f, false}});
  server.addSource(&source, "Surround");
  PhAudioTap narrow(server.sampleRate(), 2);
  PhAudioTap wide(server.sampleRate(), 8);
  server.addTap(&narrow, "Surround");
  server.addTap(&wide, "Surround");
  render();

  std::vector<float> two(static_cast<size_t>(kFrames) * 2, 0.0f);
  std::vector<float> eight(static_cast<size_t>(kFrames) * 8, 9.0f);
  ASSERT_EQ(narrow.read(two.data(), kFrames), kFrames);
  ASSERT_EQ(wide.read(eight.data(), kFrames), kFrames);
  EXPECT_NEAR(two[1], 0.2f, 1e-5f);
  EXPECT_NEAR(eight[5], 0.6f, 1e-5f);
  EXPECT_NEAR(eight[6], 0.0f, 1e-5f) << "silence past what the bus has";
  EXPECT_NEAR(eight[7], 0.0f, 1e-5f);

  server.removeTap(&narrow);
  server.removeTap(&wide);
  server.removeSource(&source);
}

// What a consumer that sized a tap from a bus watches.
TEST_F(PhAudioBusTest, TheLayoutVersionMovesWithNamesAndWidthsOnly) {
  server.setBusLayout({{"Stream", 2, 1.0f, true}});
  const uint64_t declared = server.mixLayoutVersion();

  server.setBusLayout({{"Stream", 2, 0.5f, false}});
  EXPECT_EQ(server.mixLayoutVersion(), declared)
      << "turning a bus down must not make a stream reopen";

  server.setBusLayout({{"Stream", 6, 0.5f, false}});
  EXPECT_NE(server.mixLayoutVersion(), declared);
  const uint64_t widened = server.mixLayoutVersion();
  server.setBusLayout({});
  EXPECT_NE(server.mixLayoutVersion(), widened);
}

TEST_F(PhAudioBusTest, AStemFadesOnTheMixClock) {
  const auto stem = std::make_shared<PhAudioStem>();
  ConstantSource member(0.5f), other(0.25f);
  server.bus("aside");
  {
    const PhAudioStem::Joining joining(stem);
    server.addSource(&member);
  }
  server.addSource(&other);
  const double block = double(kFrames) / server.sampleRate();
  stem->setFade({.begin = 0.0, .fadeIn = 2.0 * block, .end = 4.0 * block});

  EXPECT_NEAR(render()[0], 0.25f, 1e-6f);
  EXPECT_NEAR(render()[0], 0.25f + 0.5f * std::sqrt(0.5f), 1e-4f);
  // Another bus is no other stem.
  server.addSource(&member, "aside");
  EXPECT_FLOAT_EQ(render()[kFrames], 0.75f);
  render();
  EXPECT_FLOAT_EQ(render()[0], 0.25f);
  EXPECT_EQ(member.reads(), 5) << "faded out, it goes on";

  server.removeSource(&member);
  server.removeSource(&other);
}

TEST_F(PhAudioBusTest, AStemThatIsHeldStandsStill) {
  const auto stem = std::make_shared<PhAudioStem>();
  ConstantSource member(0.5f);
  {
    const PhAudioStem::Joining joining(stem);
    server.addSource(&member);
  }
  EXPECT_FLOAT_EQ(render()[0], 0.5f);
  stem->setHeld(true);
  // Out over a block, without a step.
  const auto out = render();
  EXPECT_FLOAT_EQ(out[0], 0.5f);
  EXPECT_LT(out[2 * (kFrames - 1)], 0.02f);
  const int reads = member.reads();
  EXPECT_FLOAT_EQ(render()[0], 0.0f);
  EXPECT_EQ(member.reads(), reads);
  stem->setHeld(false);
  EXPECT_FLOAT_EQ(render()[0], 0.0f);
  EXPECT_FLOAT_EQ(render()[0], 0.5f);

  server.removeSource(&member);
}
