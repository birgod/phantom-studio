// The device layer, exercised without a sound card.
//
// PhNullAudioBackend is what makes this possible: nothing pulls it, so the test
// decides when a callback happens and can read back exactly what the mixer
// wrote. Every assertion here would otherwise need hardware and a wait.

#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioMixSettings.hpp>
#include <audio/device/PhAudioOutputLink.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhAudioSettings.hpp>
#include <audio/device/PhAudioSource.hpp>
#include <audio/device/PhMiniaudioBackend.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioClockBridge.hpp>
#include <audio/dsp/PhAudioProcessor.hpp>
#include <audio/dsp/PhAudioProgram.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhFakeAudioBackend.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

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

struct Silence : public PhAudioCallback {
  void processAudio(const PhAudioBlock &) override {}
};

// A server whose output runs on a null device the caller drives by hand.
PhNullAudioDevice *switchToNullOutput(PhAudioServer &server) {
  server.registerBackend(std::make_shared<PhNullAudioBackend>());
  server.setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  return static_cast<PhNullAudioDevice *>(server.outputDevice());
}

} // namespace

TEST(PhAudioBackendTest, NullDevicePumpsTheCallbackByHand) {
  struct Counter : public PhAudioCallback {
    int calls = 0;
    int frames = 0;
    void processAudio(const PhAudioBlock &block) override {
      ++calls;
      frames += block.frames;
      if (block.output)
        block.output[0] = 0.5f;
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
    void processAudio(const PhAudioBlock &block) override {
      EXPECT_EQ(block.output, nullptr) << "a capture device has no output";
      if (block.input)
        got.assign(block.input, block.input + block.frames * 2);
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

TEST(PhAudioBackendTest, TheBuiltinBackendIsRegisteredAtStartup) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  EXPECT_TRUE(server.hasBackend(PhMiniaudioBackend::kName));
  server.finalize();
  EXPECT_TRUE(server.backendNames().empty());
  EXPECT_FALSE(server.isDeviceOpen());
}

TEST(PhAudioBackendTest, EveryBackendIsLiveAndADeviceNamesItsOwn) {
  PhAudioServer server;
  auto desk = std::make_shared<FakeBackend>("desk", "main");
  auto rack = std::make_shared<FakeBackend>("rack", "hw:0,0");
  server.registerBackend(desk);
  server.registerBackend(rack);

  const auto devices = server.getDevices(PhAudioDirection::Playback);
  ASSERT_EQ(devices.size(), 2u) << "one list, from all of them";
  EXPECT_EQ(devices[0].id, "desk:main");
  EXPECT_EQ(devices[1].id, "rack:hw:0,0");
  EXPECT_EQ(devices[1].host, rack->displayName());

  server.setOutputDeviceId(devices[1].id);
  EXPECT_EQ(rack->lastOpened, "hw:0,0")
      << "the backend sees its own id whole, colons and all, and nothing of "
         "the prefix";
  EXPECT_EQ(server.outputDeviceName(), "hw:0,0");
  EXPECT_EQ(desk->opens, 0) << "naming one backend's device asks no other";
}

TEST(PhAudioBackendTest, AnUnnamedDeviceIsTheFirstBackendsThatHasOne) {
  PhAudioServer server;
  server.registerBackend(std::make_shared<FakeBackend>("empty"));
  server.registerBackend(std::make_shared<FakeBackend>("desk", "main"));
  server.registerBackend(std::make_shared<FakeBackend>("rack", "iface"));

  Silence silence;
  PhAudioDeviceDesc desc;
  desc.callback = &silence;
  auto device = server.openDevice(desc);
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(device->name(), "main") << "registration order, skipping the one "
                                       "with nothing to open";
}

TEST(PhAudioBackendTest, ADeviceThatCannotBeHadOpensTheDefault) {
  PhAudioServer server;
  server.registerBackend(std::make_shared<FakeBackend>("desk", "main"));

  Silence silence;
  PhAudioDeviceDesc desc;
  desc.callback = &silence;
  // Left at the venue, a plugin this machine does not have, and a string that
  // names no backend at all: from the desk these are one event, and silence
  // explains none of them.
  for (const char *id : {"desk:gone", "asio:MOTU 16A", "no backend here"}) {
    desc.deviceId = id;
    auto device = server.openDevice(desc);
    ASSERT_NE(device, nullptr) << id;
    EXPECT_EQ(device->name(), "main") << id;
  }
}

TEST(PhAudioBackendTest, ABackendThatArrivesLateTakesTheOutputThatNamesIt) {
  PhAudioServer server;
  auto desk = std::make_shared<FakeBackend>("desk", "main");
  server.registerBackend(desk);

  // The settings are read before the plugin that owns the device has loaded.
  server.setOutputDeviceId("rack:iface");
  EXPECT_EQ(server.outputDeviceName(), "main");
  const int opensBefore = desk->opens;

  server.registerBackend(std::make_shared<FakeBackend>("other", "unrelated"));
  EXPECT_EQ(server.outputDeviceName(), "main");
  EXPECT_EQ(desk->opens, opensBefore)
      << "a backend that merely exists is no reason to move the sound";

  server.registerBackend(std::make_shared<FakeBackend>("rack", "iface"));
  EXPECT_EQ(server.outputDeviceName(), "iface");
}

TEST(PhAudioBackendTest, UnregisteringTheBackendInUseFallsBack) {
  PhAudioServer server;
  server.registerBackend(std::make_shared<FakeBackend>("desk", "main"));
  server.registerBackend(std::make_shared<FakeBackend>("rack", "iface"));
  server.setOutputDeviceId("rack:iface");
  ASSERT_EQ(server.outputDeviceName(), "iface");

  server.unregisterBackend("rack");
  EXPECT_FALSE(server.hasBackend("rack"));
  EXPECT_EQ(server.outputDeviceName(), "main")
      << "removing the backend in use must fall back, not leave none";

  server.unregisterBackend("desk");
  EXPECT_FALSE(server.isDeviceOpen());
  EXPECT_TRUE(server.outputDeviceName().empty());
}

TEST(PhAudioBackendTest, TheNullBackendIsNeverOpenedUnlessNamed) {
  PhAudioServer server;
  server.registerBackend(std::make_shared<FakeBackend>("empty"));
  server.setFormat({44100, 2, 0}); // reopens, and finds nothing
  ASSERT_FALSE(server.isDeviceOpen());

  server.registerBackend(std::make_shared<PhNullAudioBackend>());
  EXPECT_FALSE(server.isDeviceOpen())
      << "registering it must not turn a machine with no sound card into one "
         "that reports a device";

  server.setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  EXPECT_TRUE(server.isDeviceOpen());
}

// Read from whichever thread pulls the mix.
class CountingSource : public PhAudioSource {
public:
  int read(float *out, int frames, int channels) override {
    std::fill_n(out, static_cast<size_t>(frames) * channels, 0.0f);
    ++_reads;
    return frames;
  }
  int reads() const { return _reads.load(); }

  bool waitForReads(int count) const {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (reads() < count && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return reads() >= count;
  }

private:
  std::atomic<int> _reads{0};
};

// A movie keeps time by its audio being read, and a stream's sound is whatever
// reached its tap. Both stop on a machine with no sound card unless something
// still pulls the mix.
TEST(PhAudioBackendTest, TheMixIsPulledEvenWithNoDevice) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  server.unregisterBackend(PhMiniaudioBackend::kName); // no sound card
  ASSERT_FALSE(server.isDeviceOpen());

  CountingSource source;
  server.addSource(&source);
  EXPECT_TRUE(source.waitForReads(3)) << "nothing is rendering the mix";
  EXPECT_FALSE(server.isDeviceOpen())
      << "and it still does not claim to have a device";

  // A device takes over, and it is the only thing pulling from then on -- this
  // one moves when it is pumped, so the count stands still.
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);
  const int before = source.reads();
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  EXPECT_EQ(source.reads(), before);
  device->pump(16);
  EXPECT_EQ(source.reads(), before + 1);

  server.removeSource(&source);
  server.finalize();
}

TEST(PhAudioBackendTest, AServerNobodyStartedIsRenderedOnlyByHand) {
  PhAudioServer server; // never initialized
  server.setFormat({44100, 2, 0});
  CountingSource source;
  server.addSource(&source);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  EXPECT_EQ(source.reads(), 0)
      << "a test that renders the mix itself must be the only thing doing so";
  server.removeSource(&source);
}

TEST(PhAudioBackendTest, DeviceOpenIsFalseWithNoBackend) {
  PhAudioServer server; // never initialized
  EXPECT_FALSE(server.isDeviceOpen());
  EXPECT_TRUE(server.backendNames().empty());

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

  // ...and the memory goes on a control-thread call, the only thread allowed to
  // run a destructor -- but not before the mix that read the voice has come
  // back from the audio thread, which may be inside it right now.
  server.removeSource(nullptr); // publishes a mix without it
  EXPECT_FALSE(alive.expired())
      << "the mix the audio thread holds still reads this voice";
  device->pump(8); // takes the new mix
  device->pump(8); // hands the old one back
  server.removeSource(nullptr);
  EXPECT_TRUE(alive.expired());

  server.finalize();
}

// ── Routes: which bus goes to which channels of the device ──────────────────

// A stereo mix on an interface with eight outputs, which is the ordinary case
// and the one a laptop's own output never shows.
class PhAudioRouteTest : public ::testing::Test {
protected:
  static constexpr int kOutputs = 8;
  static constexpr int kFrames = 64;

  void SetUp() override {
    auto rack = std::make_shared<FakeBackend>("rack", "iface");
    rack->hardwareChannels = kOutputs;
    server.registerBackend(rack);
    server.setOutputDeviceId("rack:iface");
    device = static_cast<PhNullAudioDevice *>(server.outputDevice());
    ASSERT_NE(device, nullptr);
  }

  // One block, and the level on each of the device's channels in its first
  // frame.
  std::vector<float> pump(int frames = kFrames) {
    device->pump(frames);
    const auto &buffer = device->buffer();
    return {buffer.begin(), buffer.begin() + kOutputs};
  }

  PhAudioServer server;
  PhNullAudioDevice *device = nullptr;
};

TEST_F(PhAudioRouteTest, TheMixIsAsWideAsAskedAndTheDeviceAsWideAsItIs) {
  EXPECT_EQ(server.channels(), 2);
  EXPECT_EQ(server.outputChannels(), kOutputs);
  EXPECT_EQ(device->buffer().size(), 0u);
  device->pump(4);
  EXPECT_EQ(device->buffer().size(), 4u * kOutputs)
      << "the device is handed all of its channels";

  // Asking for a mix wider than the hardware gets one as wide as the hardware.
  server.setFormat({48000, 32, 0});
  EXPECT_EQ(server.channels(), kOutputs);
}

TEST_F(PhAudioRouteTest, UnpatchedTheMasterMixIsOnTheFirstChannels) {
  ConstantSource source(0.5f, 1 << 20);
  server.addSource(&source);
  EXPECT_EQ(pump(), (std::vector<float>{0.5f, 0.5f, 0, 0, 0, 0, 0, 0}));
  server.removeSource(&source);
}

TEST_F(PhAudioRouteTest, ARoutePutsABusOnTheChannelsItNames) {
  ConstantSource desk(0.5f, 1 << 20);
  ConstantSource sub(0.25f, 1 << 20);
  ConstantSource rear(0.8f, 1 << 20);
  server.setBusLayout({{"Sub", 1, 1.0f, false}, {"Rear", 2, 1.0f, false}});
  server.addSource(&desk);
  server.addSource(&sub, "Sub");
  server.addSource(&rear, "Rear");
  server.setRoutes({{"Sub", 2, 1.0f}, {"Rear", 4, 0.5f}});

  EXPECT_EQ(pump(),
            (std::vector<float>{0.5f, 0.5f, 0.25f, 0, 0.4f, 0.4f, 0, 0}))
      << "the master stays where it was: patching another bus is not what "
         "takes it away";

  server.removeSource(&desk);
  server.removeSource(&sub);
  server.removeSource(&rear);
}

TEST_F(PhAudioRouteTest, RoutingTheMasterMixMovesIt) {
  ConstantSource source(0.5f, 1 << 20);
  server.addSource(&source);
  server.setRoutes({{"", 6, 1.0f}});
  EXPECT_EQ(pump(), (std::vector<float>{0, 0, 0, 0, 0, 0, 0.5f, 0.5f}));

  // Twice is twice: a mix can feed two pairs of speakers.
  server.setRoutes({{"", 0, 1.0f}, {"", 6, 0.5f}});
  EXPECT_EQ(pump(), (std::vector<float>{0.5f, 0.5f, 0, 0, 0, 0, 0.25f, 0.25f}));
  server.removeSource(&source);
}

// A project patched for an interface this machine does not have.
TEST_F(PhAudioRouteTest, WhatFallsPastTheDeviceIsNotSent) {
  ConstantSource rear(0.8f, 1 << 20);
  server.setBusLayout({{"Rear", 2, 1.0f, false}});
  server.addSource(&rear, "Rear");
  server.setRoutes({{"Rear", 7, 1.0f}, {"Rear", 30, 1.0f}, {"Rear", -5, 1.0f}});
  EXPECT_EQ(pump(), (std::vector<float>{0, 0, 0, 0, 0, 0, 0, 0.8f}))
      << "the channel that fits is sent, and nothing is written elsewhere";
  server.removeSource(&rear);
}

TEST_F(PhAudioRouteTest, ARouteThatNamesNoBusSendsNothing) {
  ConstantSource source(0.5f, 1 << 20);
  server.addSource(&source);
  server.setRoutes({{"Typo", 4, 1.0f}});
  EXPECT_EQ(pump(), (std::vector<float>{0.5f, 0.5f, 0, 0, 0, 0, 0, 0}))
      << "not the master mix sent to wherever the mistyped bus was patched";
  server.removeSource(&source);
}

TEST_F(PhAudioRouteTest, TheSumOnAChannelIsClampedOnce) {
  ConstantSource loud(0.8f, 1 << 20);
  server.addSource(&loud);
  server.setRoutes({{"", 0, 1.0f}, {"", 0, 1.0f}});
  EXPECT_FLOAT_EQ(pump()[0], 1.0f);
  server.removeSource(&loud);
}

TEST_F(PhAudioRouteTest, MetersShowWhatIsLeavingTheMachine) {
  ConstantSource sub(0.25f, 1 << 20);
  server.setBusLayout({{"Sub", 1, 1.0f, false}});
  server.addSource(&sub, "Sub");
  server.setRoutes({{"Sub", 2, 2.0f}});
  pump();

  const std::vector<float> outputs = server.getOutputLevels();
  ASSERT_EQ(outputs.size(), static_cast<size_t>(kOutputs));
  EXPECT_NEAR(outputs[2], 0.5f, 1e-4f) << "after the route's gain";
  EXPECT_NEAR(outputs[0], 0.0f, 1e-4f);

  const std::vector<float> bus = server.getBusLevels("Sub");
  ASSERT_EQ(bus.size(), 1u);
  EXPECT_NEAR(bus[0], 0.25f, 1e-4f) << "the bus itself, before it";
  EXPECT_EQ(server.getBusLevels("").size(), 2u) << "the master mix";
  EXPECT_TRUE(server.getBusLevels("Typo").empty());

  // It comes back down by itself once the sound stops.
  server.removeSource(&sub);
  for (int i = 0; i < 20; ++i)
    device->pump(4800);
  EXPECT_LT(server.getOutputLevels()[2], 0.001f);
  EXPECT_LT(server.getBusLevels("Sub")[0], 0.001f);
}

// Speakers half way down the hall, and a screen that is behind the sound.
TEST_F(PhAudioRouteTest, ARouteIsLateByWhatItSays) {
  // Each sample is its own number, so that where it lands can be told.
  struct Counter : PhAudioSource {
    int64_t next = 1;
    int read(float *out, int frames, int channels) override {
      for (int f = 0; f < frames; ++f, ++next)
        for (int c = 0; c < channels; ++c)
          out[f * channels + c] = static_cast<float>(next) * 1e-5f;
      return frames;
    }
  } source;
  server.setBusLayout({{"Hall", 1, 1.0f, false}});
  server.addSource(&source, "Hall");
  server.setRoutes({{"Hall", 2, 1.0f}, {"Hall", 4, 0.5f, "", 10.0f}});
  // The block it begins in fades over from no delay.
  constexpr int kBlock = 100;
  device->pump(kBlock);
  int64_t frame = kBlock;
  const auto expectLateBy = [&](int64_t late, int blocks) {
    for (int b = 0; b < blocks; ++b) {
      device->pump(kBlock);
      const auto &buffer = device->buffer();
      for (int f = 0; f < kBlock; ++f, ++frame) {
        const float now = static_cast<float>(frame + 1) * 1e-5f;
        const float then =
            static_cast<float>(std::max<int64_t>(0, frame + 1 - late)) * 1e-5f;
        ASSERT_NEAR(buffer[f * kOutputs + 2], now, 1e-6f) << "frame " << frame;
        ASSERT_NEAR(buffer[f * kOutputs + 4], then * 0.5f, 1e-6f)
            << "frame " << frame;
      }
    }
  };
  expectLateBy(480, 10);
  // A sound that begins changes the mix, and not where this one is.
  ConstantSource other(0.0f, 1 << 20);
  server.addSource(&other);
  expectLateBy(480, 4);

  // Another delay is faded to: no step, and then it is there.
  server.setRoutes({{"Hall", 2, 1.0f}, {"Hall", 4, 0.5f, "", 2.0f}});
  float last = device->buffer()[(kBlock - 1) * kOutputs + 4];
  device->pump(kBlock);
  for (int f = 0; f < kBlock; ++f) {
    const float heard = device->buffer()[f * kOutputs + 4];
    EXPECT_NEAR(heard, last, 1e-4f) << "frame " << f;
    last = heard;
  }
  frame += kBlock;
  expectLateBy(96, 4);

  // And none is none again.
  server.setRoutes({{"Hall", 2, 1.0f}, {"Hall", 4, 0.5f}});
  device->pump(kBlock);
  frame += kBlock;
  expectLateBy(0, 4);
  server.removeSource(&source);
  server.removeSource(&other);
}

// "Which speaker is channel 6?"
TEST_F(PhAudioRouteTest, ATestToneIsOnOneChannelAndStopsByItself) {
  ConstantSource source(0.5f, 1 << 20);
  server.addSource(&source);
  server.setRoutes({{"", 0, 0.0f}}); // nothing else to hear
  server.playTestTone(5, 0.05);      // 2400 frames at 48k

  device->pump(2400);
  const auto &buffer = device->buffer();
  std::vector<float> peak(kOutputs, 0.0f);
  for (size_t i = 0; i < buffer.size(); ++i)
    peak[i % kOutputs] = std::max(peak[i % kOutputs], std::abs(buffer[i]));
  EXPECT_GT(peak[5], 0.05f);
  EXPECT_LE(peak[5], 0.11f) << "quiet: it plays into a room";
  for (int c = 0; c < kOutputs; ++c)
    if (c != 5)
      EXPECT_FLOAT_EQ(peak[static_cast<size_t>(c)], 0.0f) << "channel " << c;

  EXPECT_EQ(pump(), std::vector<float>(kOutputs, 0.0f)) << "and it is over";

  // A channel the device does not have is not a tone anywhere.
  server.playTestTone(kOutputs, 1.0);
  server.playTestTone(-1, 1.0);
  EXPECT_EQ(pump(), std::vector<float>(kOutputs, 0.0f));
  server.removeSource(&source);
}

// ── A second output device ──────────────────────────────────────────────────

// The desk's own stereo output as the main one, and an eight-output interface
// the project calls "Monitors".
class PhAudioOutputsTest : public ::testing::Test {
protected:
  static constexpr int kOutputs = 8;

  void SetUp() override {
    desk = std::make_shared<FakeBackend>("desk", "main");
    rack = std::make_shared<FakeBackend>("rack", "iface");
    rack->hardwareChannels = kOutputs;
    server.registerBackend(desk);
    server.registerBackend(rack);
    server.setOutputDeviceId("desk:main");
    server.setOutputNames({"Monitors"});
    server.setBusLayout({{"Cue", 2, 1.0f, false}});
    server.addSource(&cue, "Cue");
  }

  void TearDown() override { server.removeSource(&cue); }

  void patchMonitors() {
    server.setOutputDevices({{"Monitors", "rack:iface"}});
  }

  // What the other output's device is handed for what the mix renders now.
  // The ring between them is a queue, so what was waiting in it is played out
  // first; then the main device renders, which is what fills it, and the
  // other device takes half of that.
  std::vector<float> monitors() {
    rack->last->pump(48000);
    desk->last->pump(4800);
    rack->last->pump(2400);
    const auto &buffer = rack->last->buffer();
    return {buffer.end() - kOutputs, buffer.end()};
  }

  PhAudioServer server;
  std::shared_ptr<FakeBackend> desk;
  std::shared_ptr<FakeBackend> rack;
  ConstantSource cue{0.5f, 1 << 24};
};

TEST_F(PhAudioOutputsTest, AnOutputIsNotOpenUntilThisMachineSaysWhichDevice) {
  auto outputs = server.outputs();
  ASSERT_EQ(outputs.size(), 2u);
  EXPECT_EQ(outputs[0].name, "") << "the main output comes first";
  EXPECT_TRUE(outputs[0].open);
  EXPECT_EQ(outputs[1].name, "Monitors");
  EXPECT_FALSE(outputs[1].open);
  EXPECT_EQ(rack->opens, 0)
      << "the project names an output; it does not pick a sound card";

  patchMonitors();
  outputs = server.outputs();
  EXPECT_TRUE(outputs[1].open);
  EXPECT_EQ(outputs[1].device, "iface");
  EXPECT_EQ(outputs[1].channels, kOutputs);
}

TEST_F(PhAudioOutputsTest, ADeviceThatIsNotThereIsNotReplacedByTheDefault) {
  const int deskOpens = desk->opens;
  server.setOutputDevices({{"Monitors", "rack:left at the venue"}});
  EXPECT_FALSE(server.outputs()[1].open);
  EXPECT_EQ(desk->opens, deskOpens)
      << "the default is where the main output already is; a second mix "
         "landing on it is not a fallback";
}

TEST_F(PhAudioOutputsTest, ARouteSendsABusToTheOutputItNames) {
  patchMonitors();
  server.setRoutes({{"Cue", 2, 1.0f, "Monitors"}});

  EXPECT_EQ(monitors(), (std::vector<float>{0, 0, 0.5f, 0.5f, 0, 0, 0, 0}));
  EXPECT_NEAR(server.getOutputLevels("Monitors")[2], 0.5f, 1e-4f);
  EXPECT_NEAR(server.getOutputLevels("Monitors")[0], 0.0f, 1e-4f);

  // And not to the main one: nothing put it there.
  const auto &main = desk->last->buffer();
  EXPECT_FLOAT_EQ(main[main.size() - 1], 0.0f);
  EXPECT_TRUE(server.getOutputLevels("No such output").empty());
}

TEST_F(PhAudioOutputsTest, TheMasterMixIsOnlyOnAnotherOutputIfRoutedThere) {
  patchMonitors();
  ConstantSource desk1(0.25f, 1 << 24);
  server.addSource(&desk1);
  EXPECT_EQ(monitors(), std::vector<float>(kOutputs, 0.0f))
      << "the master's default place is on the main output";

  server.setRoutes({{"", 6, 1.0f, "Monitors"}});
  EXPECT_EQ(monitors(), (std::vector<float>{0, 0, 0, 0, 0, 0, 0.25f, 0.25f}));
  const auto &main = desk->last->buffer();
  EXPECT_FLOAT_EQ(main[main.size() - 1], 0.25f)
      << "and sending it there did not take it off the main output";
  server.removeSource(&desk1);
}

// Whoever renders the mix feeds the other outputs. With no main device that
// is the idle clock, which renders it the way this does.
TEST_F(PhAudioOutputsTest, TheMixFeedsTheOtherOutputsWhoeverRendersIt) {
  patchMonitors();
  server.setRoutes({{"Cue", 0, 1.0f, "Monitors"}});

  std::vector<float> discard(4800 * 2, 0.0f);
  server.renderMix(discard.data(), 4800, 2);
  rack->last->pump(2400);
  const auto &buffer = rack->last->buffer();
  EXPECT_FLOAT_EQ(buffer[buffer.size() - kOutputs], 0.5f);
}

TEST_F(PhAudioOutputsTest, ATestToneCanBeSentToOneChannelOfAnOutput) {
  patchMonitors();
  server.playTestTone(5, 0.5, "Monitors");
  desk->last->pump(4800);
  rack->last->pump(2400);

  const auto &buffer = rack->last->buffer();
  std::vector<float> peak(kOutputs, 0.0f);
  for (size_t i = 0; i < buffer.size(); ++i)
    peak[i % kOutputs] = std::max(peak[i % kOutputs], std::abs(buffer[i]));
  EXPECT_GT(peak[5], 0.05f);
  for (int c = 0; c < kOutputs; ++c)
    if (c != 5)
      EXPECT_FLOAT_EQ(peak[static_cast<size_t>(c)], 0.0f) << "channel " << c;

  const auto &main = desk->last->buffer();
  for (float sample : main)
    ASSERT_FLOAT_EQ(sample, 0.0f) << "and not on the main output";
}

TEST_F(PhAudioOutputsTest, RemovingAnOutputClosesItsDevice) {
  patchMonitors();
  ASSERT_TRUE(server.outputs()[1].open);
  server.setOutputNames({});
  EXPECT_EQ(server.outputs().size(), 1u);

  // Declared again, it finds the device this machine already said it has.
  server.setOutputNames({"Monitors"});
  EXPECT_TRUE(server.outputs()[1].open);
}

// ── Devices that go away and come back ──────────────────────────────────────

TEST_F(PhAudioOutputsTest, AnUnpluggedMainDeviceFallsBackAndIsTakenBackLater) {
  server.setOutputDeviceId("rack:iface");
  ASSERT_EQ(server.outputDeviceName(), "iface");

  rack->detach("iface");
  server.checkDevices();
  EXPECT_EQ(server.outputDeviceName(), "main")
      << "the default, rather than silence";
  EXPECT_EQ(server.outputs()[0].wanted, "rack:iface")
      << "what was asked for is not forgotten";

  // Nothing is reopened while it is still away.
  const int opens = desk->opens;
  server.checkDevices();
  EXPECT_EQ(desk->opens, opens);

  rack->attach("iface");
  server.checkDevices();
  EXPECT_EQ(server.outputDeviceName(), "iface");
}

TEST_F(PhAudioOutputsTest, AnUnpluggedOutputClosesAndReopensWhenItReturns) {
  patchMonitors();
  server.setRoutes({{"Cue", 0, 1.0f, "Monitors"}});
  ASSERT_TRUE(server.outputs()[1].open);

  rack->detach("iface");
  server.checkDevices();
  EXPECT_FALSE(server.outputs()[1].open);
  EXPECT_EQ(server.outputDeviceName(), "main") << "the main output stays";
  desk->last->pump(4800); // the mix goes on without it

  rack->attach("iface");
  server.checkDevices();
  ASSERT_TRUE(server.outputs()[1].open);
  EXPECT_FLOAT_EQ(monitors()[0], 0.5f) << "and its routes are in force again";
}

// A device another application holds is listed and will not open -- and so
// is a driver whose interface is unplugged. Asking for it must not disturb
// the device standing in for it, and is not done every second.
TEST_F(PhAudioOutputsTest, ADeviceThatRefusesDoesNotDisturbItsStandIn) {
  rack->busy = {"iface"};
  server.setOutputDeviceId("rack:iface");
  EXPECT_EQ(server.outputDeviceName(), "main");
  const int deskOpens = desk->opens;

  // The watcher's first look tries it, since it is listed...
  size_t asked = rack->asked.size();
  server.checkDevices();
  EXPECT_GT(rack->asked.size(), asked);
  EXPECT_EQ(desk->opens, deskOpens) << "...without closing the stand-in";

  // ...and then waits before asking again.
  asked = rack->asked.size();
  server.checkDevices();
  server.checkDevices();
  EXPECT_EQ(rack->asked.size(), asked);
  EXPECT_EQ(desk->opens, deskOpens);

  // Gone and back is asked at once, and by then it is free.
  rack->detach("iface");
  server.checkDevices();
  rack->busy.clear();
  rack->attach("iface");
  server.checkDevices();
  EXPECT_EQ(server.outputDeviceName(), "iface");
}

TEST_F(PhAudioOutputsTest, ChangingTheSettingsAsksARefusedDeviceAgain) {
  rack->busy = {"iface"};
  patchMonitors();
  server.checkDevices();
  server.checkDevices();
  EXPECT_FALSE(server.outputs()[1].open);

  rack->busy.clear();
  server.checkDevices();
  EXPECT_FALSE(server.outputs()[1].open) << "nothing said it changed";
  server.setOutputDevices({});
  patchMonitors();
  EXPECT_TRUE(server.outputs()[1].open);
}

TEST_F(PhAudioOutputsTest, ADriversSettingsWindowIsReachedThroughItsOutput) {
  EXPECT_TRUE(server.showControlPanel());
  EXPECT_EQ(desk->panels, 1);
  EXPECT_FALSE(server.showControlPanel("Monitors")) << "not open here";
  patchMonitors();
  EXPECT_TRUE(server.showControlPanel("Monitors"));
  EXPECT_EQ(rack->panels, 1);

  // An output that fell back is on some other device than the one it names.
  rack->detach("iface");
  server.setOutputDeviceId("rack:iface");
  EXPECT_FALSE(server.showControlPanel());
}

// ── The ring between two clocks ─────────────────────────────────────────────

// Every channel has to come out as the channel it went in as, through any
// number of rate corrections: a slip of one sample would move every channel
// along by one.
TEST(PhAudioClockBridgeTest, ChannelsStayTheirOwnAcrossDrift) {
  PhAudioClockBridge bridge;
  bridge.reset(48000, 3, 0.02);
  std::vector<float> in(260 * 3);
  for (size_t i = 0; i < in.size(); ++i)
    in[i] = 0.1f * static_cast<float>(i % 3 + 1);
  std::vector<float> out(256 * 3, 0.0f);

  int produced = 0;
  for (int i = 0; i < 400; ++i) {
    bridge.write(in.data(), 260); // the writer runs fast
    produced = bridge.read(out.data(), 256);
  }
  ASSERT_GT(produced, 0);
  EXPECT_GT(bridge.readRatio(), 1.0) << "the reader is catching up";
  for (int f = 0; f < produced; ++f)
    for (int c = 0; c < 3; ++c)
      ASSERT_NEAR(out[static_cast<size_t>(f) * 3 + c], 0.1f * (c + 1), 1e-5f)
          << "frame " << f << " channel " << c;
  EXPECT_EQ(bridge.overrunFrames(), 0u);
}

TEST(PhAudioClockBridgeTest, NothingIsReadUntilTheRingHasFilledOnce) {
  PhAudioClockBridge bridge;
  bridge.reset(48000, 1, 0.02); // 960 frames
  std::vector<float> in(480, 0.5f);
  std::vector<float> out(64, 9.0f);

  bridge.write(in.data(), 480);
  EXPECT_EQ(bridge.read(out.data(), 64), 0);
  EXPECT_FLOAT_EQ(out[0], 9.0f) << "and what it did not produce is untouched";

  bridge.write(in.data(), 480);
  bridge.write(in.data(), 480);
  EXPECT_EQ(bridge.read(out.data(), 64), 64);
  EXPECT_FLOAT_EQ(out[0], 0.5f);
}

// ── Taking things out of a mix that is being rendered ───────────────────────

// Slow on purpose, and says where it is: `inside` while a block is reading it.
class LingeringSource : public PhAudioSource {
public:
  std::atomic<bool> inside{false};
  std::atomic<int> reads{0};

  int read(float *out, int frames, int channels) override {
    inside = true;
    ++reads;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    std::fill_n(out, static_cast<size_t>(frames) * channels, 0.0f);
    inside = false;
    return frames;
  }
};

// Something that renders the mix on its own thread, the way a device does.
struct Puller {
  PhAudioServer &server;
  std::atomic<bool> stop{false};
  std::thread thread;

  explicit Puller(PhAudioServer &s) : server(s) {
    thread = std::thread([this] {
      std::vector<float> block(64 * 2);
      while (!stop) {
        std::fill(block.begin(), block.end(), 0.0f);
        server.renderMix(block.data(), 64, 2);
      }
    });
  }
  ~Puller() {
    stop = true;
    thread.join();
  }
};

// The caller destroys a source as soon as removeSource() returns. A block that
// was already reading it has to be let finish first.
TEST(PhAudioBackendTest, RemovingASourceOutwaitsTheBlockThatIsReadingIt) {
  PhAudioServer server;
  auto source = std::make_unique<LingeringSource>();
  server.addSource(source.get());
  {
    Puller puller(server);
    for (int round = 0; round < 3; ++round) {
      while (!source->inside)
        std::this_thread::yield();
      server.removeSource(source.get());
      EXPECT_FALSE(source->inside)
          << "returned while the audio thread was still inside read()";
      server.addSource(source.get());
    }
    server.removeSource(source.get());
    const int reads = source->reads;
    source.reset(); // what a caller does next
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_GE(reads, 3);
  }
}

// A source that takes itself out from inside the mix is the block in
// progress. Waiting for that block would be waiting for itself.
TEST(PhAudioBackendTest, ASourceCanRemoveItselfFromInsideTheMix) {
  struct Leaving : public PhAudioSource {
    PhAudioServer *server = nullptr;
    int reads = 0;
    int read(float *out, int frames, int channels) override {
      std::fill_n(out, static_cast<size_t>(frames) * channels, 0.0f);
      ++reads;
      server->removeSource(this);
      return frames;
    }
  } leaving;

  PhAudioServer server;
  leaving.server = &server;
  server.addSource(&leaving);

  std::vector<float> block(64 * 2, 0.0f);
  const auto started = std::chrono::steady_clock::now();
  server.renderMix(block.data(), 64, 2);
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::milliseconds(500));
  server.renderMix(block.data(), 64, 2);
  EXPECT_EQ(leaving.reads, 1) << "and it is gone from the next block";
}

// Every scene runtime adds and removes its own sources from its own thread.
TEST(PhAudioBackendTest, SourcesComeAndGoFromSeveralThreadsAtOnce) {
  PhAudioServer server;
  server.setBusLayout({{"Stream", 2, 1.0f, false}});
  Puller puller(server);

  std::vector<std::thread> scenes;
  std::atomic<int> rounds{0};
  for (int t = 0; t < 4; ++t)
    scenes.emplace_back([&, t] {
      for (int i = 0; i < 200; ++i) {
        auto source = std::make_unique<ConstantSource>(0.1f, 1 << 20);
        server.addSource(source.get(), (t + i) % 2 ? "Stream" : "");
        server.removeSource(source.get());
        ++rounds;
      }
    });
  for (auto &scene : scenes)
    scene.join();
  EXPECT_EQ(rounds, 800);
  EXPECT_EQ(server.busNames().size(), 2u);
}

// ── Settings at startup ─────────────────────────────────────────────────────

// The user's settings are read before the audio server exists. If it did not
// take them as it starts, a chosen device would hold only until the next
// launch -- with the setting still showing the choice.
TEST(PhAudioBackendTest, TheSavedSettingsAreInForceFromTheStart) {
  PhSettingsServer settings;
  ASSERT_TRUE(settings.initialize());
  auto *audio = PhSettingsServer::section<PhAudioSettings>();
  auto *mix = PhSettingsServer::section<PhAudioMixSettings>();
  ASSERT_NE(audio, nullptr);
  ASSERT_NE(mix, nullptr);
  const PhAudioSettings audioWas = *audio;
  const PhAudioMixSettings mixWas = *mix;
  audio->outputDevice = "rack:an interface";
  audio->sampleRate = 44100;
  mix->masterGain = 0.25f;
  mix->buses = {{"Stream", 2, 1.0f, false}};
  mix->routes = {{"Stream", 2, 1.0f}};
  mix->outputs = {"Monitors"};

  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  EXPECT_EQ(server.outputDeviceId(), "rack:an interface");
  EXPECT_EQ(server.sampleRate(), 44100);
  EXPECT_EQ(server.busNames(), (std::vector<std::string>{"Master", "Stream"}));
  EXPECT_FLOAT_EQ(server.masterBus()->gain(), 0.25f);
  EXPECT_EQ(server.routes(), (std::vector<PhAudioRoute>{{"Stream", 2, 1.0f}}));
  ASSERT_EQ(server.outputs().size(), 2u);
  EXPECT_EQ(server.outputs()[1].name, "Monitors");
  server.finalize();

  *audio = audioWas;
  *mix = mixWas;
  settings.finalize();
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

// A sound of its own: it does not read what it is given.
class ToneProcessor : public PhAudioProcessor {
private:
  float _value;

public:
  explicit ToneProcessor(float value) : _value(value) {}
  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, _value);
  }
};

std::unique_ptr<PhAudioChain> toneChain(float value, int channels) {
  auto chain = std::make_unique<PhAudioChain>();
  const int out = chain->addBuffer(channels);
  chain->addProcess(std::make_unique<ToneProcessor>(value),
                    std::vector<PhAudioChain::Port>{}, std::vector<int>{out});
  chain->setOutputBuffer(out);
  PhAudioProcessSetup setup;
  setup.inputChannels = channels;
  setup.outputChannels = channels;
  setup.blockSize = 64;
  chain->prepare(setup);
  return chain;
}

// Past the few milliseconds a change takes to be let out.
constexpr int kSettled = 1024;

float lastSample(const PhNullAudioDevice &device) {
  return device.buffer()[(kSettled - 1) * device.format().channels];
}

} // namespace

TEST(PhAudioBackendTest, AnEffectRunsOverTheMixAndSwapsWhileRunning) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);

  ConstantSource tone(0.25f, 1 << 20);
  server.addSource(&tone);

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.25f) << "no chain yet";
  EXPECT_EQ(server.programCount(), 0u);

  auto program = std::make_shared<PhAudioProgram>();
  program->publish(gainChain(2.0f, server.channels()));
  server.addProgram(program);
  EXPECT_EQ(server.programCount(), 1u);
  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.5f) << "the chain ran over the mix";

  // Swapped while the device is running: the audio thread takes the new one at
  // the next block and never waited for it to be built.
  // It is where it was at first, and gets to where it is going at once.
  program->publish(gainChain(4.0f, server.channels()));
  device->pump(kSettled);
  EXPECT_NEAR(device->buffer()[0], 0.5f, 0.01f) << "no step to be heard";
  EXPECT_FLOAT_EQ(lastSample(*device), 1.0f);

  program->publish(nullptr);
  device->pump(kSettled);
  EXPECT_FLOAT_EQ(lastSample(*device), 0.25f)
      << "an empty chain is a pass-through, not the last one still running";

  server.removeProgram(program);

  server.removeSource(&tone);
  server.finalize();
}

TEST(PhAudioBackendTest, ProgramsPlayTogetherAndAnEffectHearsThemAll) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  PhNullAudioDevice *device = switchToNullOutput(server);
  ASSERT_NE(device, nullptr);
  ConstantSource source(0.1f, 1 << 20);
  server.addSource(&source);

  // The effect first: what plays into it need not be there yet.
  auto effect = std::make_shared<PhAudioProgram>();
  effect->publish(gainChain(2.0f, server.channels()));
  server.addProgram(effect);
  auto one = std::make_shared<PhAudioProgram>();
  one->publish(toneChain(0.1f, server.channels()));
  server.addProgram(one);
  auto other = std::make_shared<PhAudioProgram>();
  other->publish(toneChain(0.2f, server.channels()));
  server.addProgram(other);

  device->pump(kSettled);
  EXPECT_NEAR(lastSample(*device), 0.8f, 1e-5f)
      << "the source and both patches, twice as loud";

  // Taking one away leaves the others, and is a glide rather than a step.
  server.removeProgram(other);
  EXPECT_EQ(server.programCount(), 2u);
  device->pump(kSettled);
  EXPECT_NEAR(device->buffer()[0], 0.8f, 0.01f);
  for (int f = 1; f < kSettled; ++f)
    ASSERT_LT(std::abs(device->buffer()[f * device->format().channels] -
                       device->buffer()[(f - 1) * device->format().channels]),
              0.01f)
        << "at frame " << f;
  EXPECT_NEAR(lastSample(*device), 0.4f, 1e-5f);
  EXPECT_TRUE(other->isFinished());

  server.removeProgram(effect);
  device->pump(kSettled);
  EXPECT_NEAR(lastSample(*device), 0.2f, 1e-5f);

  server.removeProgram(one);
  server.removeSource(&source);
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
  auto program = std::make_shared<PhAudioProgram>();
  program->publish(gainChain(0.5f, server.channels()));
  server.addProgram(program);

  device->pump(16);
  EXPECT_FLOAT_EQ(device->buffer()[0], 0.8f);

  server.removeProgram(program);
  server.removeSource(&a);
  server.removeSource(&b);
  server.finalize();
}

// A started server holds no device until something is to be heard: an empty
// project, a headless tool or a runtime that plays nothing leaves the
// headphones alone. The format is already the one asked for, so what decodes
// ahead of the first sound decodes at the rate the device is then asked for.
TEST(PhAudioBackendTest, NothingIsOpenedUntilSomethingIsToBeHeard) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  server.unregisterBackend(PhMiniaudioBackend::kName); // no sound card
  auto desk = std::make_shared<FakeBackend>("desk", "main");
  server.registerBackend(desk);
  EXPECT_FALSE(server.isOpened());
  EXPECT_FALSE(server.isDeviceOpen());
  EXPECT_EQ(desk->opens, 0);
  EXPECT_EQ(server.format().sampleRate, PhAudioFormat{}.sampleRate);

  CountingSource source;
  server.addSource(&source);
  EXPECT_TRUE(server.isOpened());
  EXPECT_TRUE(server.isDeviceOpen());
  EXPECT_EQ(server.outputDeviceName(), "main");
  server.removeSource(&source);
  server.finalize();
}

// Choosing a device is setting up the sound: that opens it, without waiting
// for something to play.
TEST(PhAudioBackendTest, ChoosingADeviceOpensIt) {
  PhAudioServer server;
  ASSERT_TRUE(server.initialize());
  server.unregisterBackend(PhMiniaudioBackend::kName);
  server.registerBackend(std::make_shared<FakeBackend>("desk", "main"));
  server.registerBackend(std::make_shared<FakeBackend>("rack", "iface"));
  ASSERT_FALSE(server.isOpened());
  server.setOutputDeviceId("rack:iface");
  EXPECT_TRUE(server.isOpened());
  EXPECT_EQ(server.outputDeviceName(), "iface");
  server.finalize();
}
