// The device layer, exercised without a sound card.
//
// PhNullAudioBackend is what makes this possible: nothing pulls it, so the test
// decides when a callback happens and can read back exactly what the mixer
// wrote. Every assertion here would otherwise need hardware and a wait.

#include <PhAudioChain.hpp>
#include <PhAudioProcessor.hpp>
#include <PhAudioServer.hpp>
#include <PhAudioSource.hpp>
#include <PhMiniaudioBackend.hpp>
#include <PhNullAudioBackend.hpp>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace {

// Emits a constant value on every channel for `frames` frames, then finishes.
class ConstantSource : public PhAudioSource {
private:
  float _value;
  int _remaining;

public:
  ConstantSource(float value, int frames) : _value(value), _remaining(frames) {}

  int read(float *out, int frames, int channels) override {
    const int n = std::min(frames, _remaining);
    for (int i = 0; i < n * channels; ++i)
      out[i] = _value;
    _remaining -= n;
    return n;
  }

  bool isFinished() const override { return _remaining <= 0; }
};

// A server whose output runs on a null device the caller drives by hand.
PhNullAudioDevice *switchToNullOutput(PhAudioServer &server) {
  server.registerBackend(std::make_shared<PhNullAudioBackend>());
  server.setDefaultBackend(PhNullAudioBackend::kName);
  return static_cast<PhNullAudioDevice *>(server.getOutputDevice());
}

} // namespace

TEST(PhAudioBackendTest, NullDevicePumpsTheCallbackByHand) {
  struct Counter : public PhAudioCallback {
    int calls = 0;
    int frames = 0;
    void processAudio(const float *, float *output, int f, int) override {
      ++calls;
      frames += f;
      if (output)
        output[0] = 0.5f;
    }
  } counter;

  PhNullAudioBackend backend;
  PhAudioDeviceDesc desc;
  desc.callback = &counter;
  auto device = backend.openDevice(desc);

  ASSERT_NE(device, nullptr);
  EXPECT_TRUE(device->isOpen());
  EXPECT_EQ(device->format().channels, 2);

  auto *nullDevice = static_cast<PhNullAudioDevice *>(device.get());
  EXPECT_EQ(counter.calls, 0) << "a null device must not run on its own";

  nullDevice->pump(64);
  EXPECT_EQ(counter.calls, 1);
  EXPECT_EQ(counter.frames, 64);
  EXPECT_FLOAT_EQ(nullDevice->buffer()[0], 0.5f);
  EXPECT_EQ(nullDevice->buffer().size(), 64u * 2u);

  nullDevice->pump(0);
  EXPECT_EQ(counter.calls, 1) << "an empty pump is not a callback";
}

TEST(PhAudioBackendTest, CaptureDeviceHandsTheBufferToTheCallback) {
  struct Recorder : public PhAudioCallback {
    std::vector<float> got;
    void processAudio(const float *input, float *output, int frames,
                      int) override {
      EXPECT_EQ(output, nullptr) << "a capture device has no output";
      if (input)
        got.assign(input, input + frames * 2);
    }
  } recorder;

  PhNullAudioBackend backend;
  PhAudioDeviceDesc desc;
  desc.direction = PhAudioDirection::Capture;
  desc.callback = &recorder;
  auto device = backend.openDevice(desc);
  ASSERT_NE(device, nullptr);

  auto *nullDevice = static_cast<PhNullAudioDevice *>(device.get());
  nullDevice->buffer().assign(8 * 2, 0.25f);
  nullDevice->pump(8);

  ASSERT_EQ(recorder.got.size(), 16u);
  EXPECT_FLOAT_EQ(recorder.got[0], 0.25f);
}

TEST(PhAudioBackendTest, OpeningWithoutACallbackFails) {
  PhNullAudioBackend nullBackend;
  PhMiniaudioBackend systemBackend;
  PhAudioDeviceDesc desc; // no callback

  EXPECT_EQ(nullBackend.openDevice(desc), nullptr);
  EXPECT_EQ(systemBackend.openDevice(desc), nullptr)
      << "a device with nothing to call is never worth opening";
}

TEST(PhAudioBackendTest, ServerRegistersBackendsAndKeepsTheFirstAsDefault) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());

  // initialize() registers the builtin backend, which becomes the default.
  EXPECT_TRUE(server.hasBackend(PhMiniaudioBackend::kName));
  ASSERT_NE(server.getDefaultBackend(), nullptr);
  EXPECT_EQ(server.getDefaultBackend()->name(), PhMiniaudioBackend::kName);

  server.registerBackend(std::make_shared<PhNullAudioBackend>());
  EXPECT_EQ(server.getBackendNames().size(), 2u);
  EXPECT_EQ(server.getDefaultBackend()->name(), PhMiniaudioBackend::kName)
      << "registering must not change which backend is in use";

  server.setDefaultBackend(PhNullAudioBackend::kName);
  ASSERT_NE(server.getDefaultBackend(), nullptr);
  EXPECT_EQ(server.getDefaultBackend()->name(), PhNullAudioBackend::kName);

  // Switching reopens the output, so a headless run that had no device has one.
  EXPECT_TRUE(server.isDeviceOpen());
  EXPECT_NE(server.getOutputDevice(), nullptr);

  server.finalize();
}

TEST(PhAudioBackendTest, UnregisteringTheDefaultFallsBackAndReopens) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  ASSERT_NE(switchToNullOutput(server), nullptr);
  ASSERT_TRUE(server.isDeviceOpen());

  server.unregisterBackend(PhNullAudioBackend::kName);
  EXPECT_FALSE(server.hasBackend(PhNullAudioBackend::kName));
  ASSERT_NE(server.getDefaultBackend(), nullptr);
  EXPECT_EQ(server.getDefaultBackend()->name(), PhMiniaudioBackend::kName)
      << "removing the backend in use must fall back, not leave none";

  server.finalize();
  EXPECT_EQ(server.getDefaultBackend(), nullptr);
  EXPECT_FALSE(server.isDeviceOpen());
}

TEST(PhAudioBackendTest, DeviceOpenIsFalseWithNoBackend) {
  PhAudioServer server; // never initialized
  EXPECT_FALSE(server.isDeviceOpen());
  EXPECT_EQ(server.getDefaultBackend(), nullptr);
  EXPECT_TRUE(server.getBackendNames().empty());

  PhAudioDeviceDesc desc;
  EXPECT_EQ(server.openDevice(desc), nullptr);

  // The format is still readable, so upstream code that asks what to produce
  // gets an answer without a device.
  EXPECT_EQ(server.sampleRate(), PhAudioFormat{}.sampleRate);
  EXPECT_EQ(server.channels(), PhAudioFormat{}.channels);
}

TEST(PhAudioBackendTest, MixerSumsSourcesAndDropsFinishedOnes) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  ConstantSource quiet(0.25f, 1 << 20);
  ConstantSource brief(0.5f, 32);
  server.addSource(&quiet);
  server.addSource(&brief);

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.75f) << "sources sum";

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.75f) << "brief has 32 frames exactly";

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.25f)
      << "a finished source is dropped, not held at its last value";

  server.removeSource(&quiet);
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.0f) << "silence, not stale samples";

  server.finalize();
}

TEST(PhAudioBackendTest, MixIsClampedAndGainApplies) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  ConstantSource loud(0.8f, 1 << 20);
  ConstantSource louder(0.8f, 1 << 20);
  server.addSource(&loud);
  server.addSource(&louder);

  device->pump(8);
  EXPECT_FLOAT_EQ(device->buffer()[0], 1.0f) << "1.6 clamps to 1.0";

  louder.setGain(0.0f);
  device->pump(8);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.8f);

  server.removeSource(&loud);
  server.removeSource(&louder);
  server.finalize();
}

TEST(PhAudioBackendTest, OneShotVoicesAreDroppedWhenFinished) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  auto voice = std::make_shared<ConstantSource>(0.5f, 8);
  std::weak_ptr<ConstantSource> alive = voice;
  server.playOneShot(voice);
  voice.reset();

  device->pump(8);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.5f);

  // Finished: it stops being mixed immediately...
  device->pump(8);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.0f);
  EXPECT_FALSE(alive.expired())
      << "...but the audio thread does not free things, so it is still alive";

  // ...and the memory goes on the next control-thread call, which is the only
  // thread allowed to run a destructor.
  server.removeSource(nullptr);
  EXPECT_TRUE(alive.expired());

  server.finalize();
}

// ── Channel layout ──────────────────────────────────────────────────────────
//
// The fixed stereo constants are gone; what replaced them has to actually work
// at other channel counts, or "the format is data now" is only true on paper.

TEST(PhAudioBackendTest, ChannelMapSpreadsMonoAndFoldsDown) {
  const float mono[2] = {0.5f, 0.25f};
  float quad[8] = {};
  phMapAudioChannels(mono, 1, quad, 4, 2);
  for (int c = 0; c < 4; ++c)
    EXPECT_FLOAT_EQ(quad[c], 0.5f) << "mono reaches every channel, c=" << c;
  EXPECT_FLOAT_EQ(quad[4], 0.25f);

  const float stereo[2] = {1.0f, 0.0f};
  float down[1] = {};
  phMapAudioChannels(stereo, 2, down, 1, 1);
  EXPECT_FLOAT_EQ(down[0], 0.5f) << "a mono destination averages";

  float wide[4] = {9.0f, 9.0f, 9.0f, 9.0f};
  phMapAudioChannels(stereo, 2, wide, 4, 1);
  EXPECT_FLOAT_EQ(wide[0], 1.0f);
  EXPECT_FLOAT_EQ(wide[1], 0.0f);
  EXPECT_FLOAT_EQ(wide[2], 0.0f) << "channels with no source are silent";
  EXPECT_FLOAT_EQ(wide[3], 0.0f);
}

TEST(PhAudioBackendTest, MixerRunsAtWhateverTheDeviceAsksFor) {
  // A source that reports the channel count it was pulled at.
  struct Probe : public PhAudioSource {
    int lastChannels = 0;
    int read(float *out, int frames, int channels) override {
      lastChannels = channels;
      for (int i = 0; i < frames * channels; ++i)
        out[i] = 0.5f;
      return frames;
    }
  } probe;

  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  server.setFormat({48000, 6, 0});
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  EXPECT_EQ(server.channels(), 6);
  server.addSource(&probe);
  device->pump(4);

  EXPECT_EQ(probe.lastChannels, 6) << "the device's count reaches the source";
  EXPECT_EQ(device->buffer().size(), 4u * 6u);
  EXPECT_FLOAT_EQ(device->buffer()[5], 0.5f) << "the sixth channel is written";

  server.removeSource(&probe);
  server.finalize();
}

// ── Master chain ────────────────────────────────────────────────────────────

namespace {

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

std::unique_ptr<PhAudioChain> gainChain(float gain, int channels) {
  auto chain = std::make_unique<PhAudioChain>();
  const int in = chain->addBuffer(channels);
  const int out = chain->addBuffer(channels);
  chain->setInputBuffer(in);
  chain->addProcess(std::make_unique<GainProcessor>(gain), in, out);
  chain->setOutputBuffer(out);
  PhAudioProcessSetup setup;
  setup.inputChannels = channels;
  setup.outputChannels = channels;
  setup.blockSize = 64;
  chain->prepare(setup);
  return chain;
}

} // namespace

TEST(PhAudioBackendTest, TheChainRunsOverTheMixAndSwapsWhileRunning) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  ConstantSource tone(0.25f, 1 << 20);
  server.addSource(&tone);

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.25f) << "no chain yet";
  EXPECT_FALSE(server.hasChain());

  server.setChain(gainChain(2.0f, server.channels()));
  EXPECT_TRUE(server.hasChain());
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.5f) << "the chain ran over the mix";

  // Swapped while the device is running: the audio thread takes the new one at
  // the next block and never waited for it to be built.
  server.setChain(gainChain(4.0f, server.channels()));
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 1.0f);

  server.setChain(nullptr);
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.25f)
      << "an empty chain is a pass-through, not the last one still running";

  server.removeSource(&tone);
  server.finalize();
}

TEST(PhAudioBackendTest, ClampingHappensAfterTheChainNotBefore) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  // A master effect wants the headroom the mix has. Halving a signal that was
  // squared off first would give 0.5; halving the real 1.6 gives 0.8.
  ConstantSource a(0.8f, 1 << 20);
  ConstantSource b(0.8f, 1 << 20);
  server.addSource(&a);
  server.addSource(&b);
  server.setChain(gainChain(0.5f, server.channels()));

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.8f);

  server.removeSource(&a);
  server.removeSource(&b);
  server.finalize();
}
