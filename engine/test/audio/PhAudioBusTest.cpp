#include "PhAudioBus.hpp"
#include "PhAudioServer.hpp"
#include "PhAudioSource.hpp"
#include <cmath>
#include <gtest/gtest.h>
#include <vector>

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
  EXPECT_EQ(server.getBusNames().size(), 1u);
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
  stream->addTap(&tap);
  server.busChanged();

  const std::vector<float> out = render();
  EXPECT_NEAR(out[0], 0.0f, 1e-5f) << "not on the speakers";

  std::vector<float> pulled(static_cast<size_t>(kFrames) * server.channels(),
                            0.0f);
  const int got = tap.read(pulled.data(), kFrames);
  EXPECT_EQ(got, kFrames);
  EXPECT_NEAR(pulled[0], 0.5f, 1e-5f) << "but present at the tap";

  stream->removeTap(&tap);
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

  tap.write(block.data(), 100);
  EXPECT_LE(tap.available(), 48);

  std::vector<float> out(48, -1.0f);
  const int got = tap.read(out.data(), 48);
  ASSERT_GT(got, 0);
  // What survived is the tail of what was written.
  EXPECT_NEAR(out[got - 1], 99.0f, 1e-5f);
}
