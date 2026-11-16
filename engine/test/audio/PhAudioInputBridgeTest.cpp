// Inputs: a recording device listened to once however many want it, an input
// being some of that device's channels, and what was captured reaching the
// mix across two clocks.
//
// Driven by hand, like the output tests: the test decides when the input
// device has captured a block and when the output device asks for one, which
// is the only way to say anything exact about two clocks.

#include <audio/device/PhAudioInputBridge.hpp>
#include <audio/device/PhAudioOutputLink.hpp>
#include <audio/device/PhAudioServer.hpp>
#include "PhFakeAudioBackend.hpp"

#include <memory>
#include <vector>

#include <gtest/gtest.h>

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

// ── One device, both ways ───────────────────────────────────────────────────
//
// An interface that is the output and carries the inputs is one device with
// one clock. Opened once, both ways, what it records is in the block being
// rendered -- and a driver that gives itself to one client could not be
// opened a second time to record anyway.

namespace {

// An eight-output, four-input interface on a driver that opens once. "spare"
// is the machine's default device, which is where the mix goes without it.
struct Interface {
  static constexpr int kOutputs = 8;
  static constexpr int kInputs = 4;

  PhAudioServer server;
  std::shared_ptr<FakeBackend> rack =
      std::make_shared<FakeBackend>("rack", "spare", "iface");
  PhAudioInputBridge bridge;

  explicit Interface(bool opensBothWays = true, bool exclusive = true) {
    rack->hardwareChannels = kOutputs;
    rack->hardwareInputs = kInputs;
    rack->duplex = opensBothWays;
    rack->exclusive = exclusive;
    server.registerBackend(rack);
    server.setInputDevices({{"mic", "rack:iface"}});
    server.setOutputDeviceId("rack:iface");
  }

  ~Interface() { bridge.close(); }

  PhNullAudioDevice *device() const {
    return static_cast<PhNullAudioDevice *>(server.getOutputDevice());
  }

  // One block of the interface: it records `value * (c + 1)` on input c, and
  // plays what the mix made of that.
  void block(PhNullAudioDevice *device, int frames, float value) {
    auto &input = device->input();
    input.resize(static_cast<size_t>(frames) * kInputs);
    for (size_t i = 0; i < input.size(); ++i)
      input[i] = value * static_cast<float>(i % kInputs + 1);
    device->pump(frames);
  }
};

} // namespace

TEST(PhAudioDuplexTest, AnInputOnTheOutputsDeviceOpensItOnceBothWays) {
  Interface i;
  i.bridge.open(i.server, "mic");

  EXPECT_EQ(i.rack->openCount(), 1) << "one stream, not one each way";
  EXPECT_EQ(i.rack->asked.back(), PhAudioDirection::Duplex);

  const PhAudioOutputInfo main = i.server.getOutputs().front();
  EXPECT_EQ(main.channels, Interface::kOutputs);
  EXPECT_EQ(main.inputChannels, Interface::kInputs);

  const PhAudioInputInfo mic = i.server.getInput("mic");
  EXPECT_TRUE(mic.open);
  EXPECT_TRUE(mic.duplex);
  EXPECT_EQ(mic.device, "iface");
  EXPECT_EQ(mic.channels, Interface::kInputs)
      << "as wide as what the device records, not what it plays";
}

TEST(PhAudioDuplexTest, WhatIsRecordedIsInTheBlockBeingPlayed) {
  Interface i;
  i.bridge.open(i.server, "mic", /*firstChannel*/ 2);

  // The first block, with nothing buffered beforehand: across two clocks this
  // would be silence until a ring had filled.
  i.block(i.device(), 64, 0.1f);
  EXPECT_NEAR(i.device()->buffer()[0], 0.3f, 1e-5f);
  EXPECT_NEAR(i.device()->buffer()[1], 0.3f, 1e-5f);
  EXPECT_TRUE(i.bridge.isDirect());
  EXPECT_DOUBLE_EQ(i.bridge.latency(), 0.0);

  // And each block is its own: nothing of the last one is left over.
  i.block(i.device(), 64, 0.0f);
  EXPECT_FLOAT_EQ(i.device()->buffer()[0], 0.0f);
  i.block(i.device(), 256, 0.2f);
  EXPECT_NEAR(i.device()->buffer()[255 * Interface::kOutputs], 0.6f, 1e-5f);

  const std::vector<float> levels = i.server.getInputLevels("mic");
  ASSERT_EQ(levels.size(), static_cast<size_t>(Interface::kInputs));
  EXPECT_NEAR(levels[3], 0.8f, 1e-4f);
}

// A scene that starts or stops listening is not a reason to close a running
// output: which way a device is opened follows what is patched.
TEST(PhAudioDuplexTest, ListenersComingAndGoingDoNotReopenTheOutput) {
  Interface i;
  const int opens = i.rack->opens;
  i.bridge.open(i.server, "mic");
  i.bridge.close();
  EXPECT_FALSE(i.server.getInput("mic").listening);
  i.bridge.open(i.server, "mic");
  EXPECT_EQ(i.rack->opens, opens);
  EXPECT_EQ(i.rack->openCount(), 1);

  i.block(i.device(), 64, 0.5f);
  EXPECT_NEAR(i.device()->buffer()[0], 0.5f, 1e-5f);
}

TEST(PhAudioDuplexTest, PatchingAnInputToTheOutputsDeviceTurnsItRound) {
  Interface i;
  i.server.setInputDevices({});
  EXPECT_EQ(i.rack->asked.back(), PhAudioDirection::Playback)
      << "nothing patched to it: it only plays";
  EXPECT_EQ(i.server.getOutputs().front().inputChannels, 0);

  i.bridge.open(i.server, "mic"); // the default input meanwhile
  i.server.setInputDevices({{"mic", "rack:iface"}});
  EXPECT_EQ(i.rack->asked.back(), PhAudioDirection::Duplex);
  EXPECT_EQ(i.rack->openCount(), 1)
      << "the stream it had on the default input is gone";
  EXPECT_TRUE(i.server.getInput("mic").duplex);

  i.block(i.device(), 64, 0.5f);
  EXPECT_NEAR(i.device()->buffer()[0], 0.5f, 1e-5f);
}

// PulseAudio, WASAPI: a card's two halves are two devices. The output opens
// one way and the input apart from it, across a ring as before.
TEST(PhAudioDuplexTest, AHostThatWillNotOpenBothWaysOpensTheTwoApart) {
  Interface i(/*opensBothWays*/ false, /*exclusive*/ false);
  ASSERT_GE(i.rack->asked.size(), 2u);
  EXPECT_EQ(i.rack->asked[i.rack->asked.size() - 2], PhAudioDirection::Duplex);
  EXPECT_EQ(i.rack->asked.back(), PhAudioDirection::Playback);
  PhNullAudioDevice *output = i.device();
  ASSERT_NE(output, nullptr);
  EXPECT_EQ(output->name(), "iface") << "the device asked for, not the default";

  i.bridge.open(i.server, "mic");
  EXPECT_EQ(i.rack->openCount(), 2);
  EXPECT_FALSE(i.server.getInput("mic").duplex);
  PhNullAudioDevice *input = i.rack->last;
  ASSERT_NE(input, output);

  // Asked once. A settings edit that changes nothing here must not close the
  // output to ask again.
  const int opens = i.rack->opens;
  i.server.setInputDevices({{"mic", "rack:iface"}, {"other", "rack:spare"}});
  EXPECT_EQ(i.rack->opens, opens);

  input->buffer().assign(static_cast<size_t>(4096) * Interface::kOutputs, 0.5f);
  input->pump(4096);
  output->pump(64);
  EXPECT_NEAR(output->buffer()[0], 0.5f, 1e-4f);
  EXPECT_FALSE(i.bridge.isDirect());
}

TEST(PhAudioDuplexTest,
     AnInterfaceThatIsUnpluggedTakesItsInputsAndBringsThemBack) {
  Interface i;
  i.bridge.open(i.server, "mic");

  i.rack->detach("iface");
  i.server.checkDevices();
  ASSERT_NE(i.device(), nullptr);
  EXPECT_EQ(i.device()->name(), "spare") << "the mix carries on";
  EXPECT_FALSE(i.server.getInput("mic").open)
      << "and the default device does not stand in for the interface's input";
  i.device()->pump(64);
  EXPECT_FLOAT_EQ(i.device()->buffer()[0], 0.0f);

  ASSERT_TRUE(i.rack->waitUntilClosed("iface"));
  i.rack->attach("iface");
  i.server.checkDevices();
  ASSERT_EQ(i.device()->name(), "iface");
  EXPECT_EQ(i.rack->openCount(), 1);
  EXPECT_TRUE(i.server.getInput("mic").duplex);
  i.block(i.device(), 64, 0.5f);
  EXPECT_NEAR(i.device()->buffer()[0], 0.5f, 1e-5f);
}

// The interface as a second output, the desk's own as the main one. Its
// inputs still arrive on its one stream -- but that is not the mix's clock,
// so they cross a ring.
TEST(PhAudioDuplexTest, AnInputRidesASecondOutputsDeviceAcrossARing) {
  PhAudioServer server;
  auto desk = std::make_shared<FakeBackend>("desk", "out");
  auto rack = std::make_shared<FakeBackend>("rack", "iface");
  rack->hardwareChannels = 8;
  rack->hardwareInputs = 4;
  rack->duplex = true;
  rack->exclusive = true;
  server.registerBackend(desk);
  server.registerBackend(rack);
  server.setOutputDeviceId("desk:out");
  PhNullAudioDevice *main = desk->last;
  server.setInputDevices({{"mic", "rack:iface"}});
  server.setOutputNames({"Stage"});
  server.setOutputDevices({{"Stage", "rack:iface"}});
  ASSERT_EQ(rack->asked.back(), PhAudioDirection::Duplex);
  PhNullAudioDevice *stage = rack->last;

  PhAudioInputBridge bridge;
  bridge.open(server, "mic", /*firstChannel*/ 1);
  EXPECT_EQ(rack->openCount(), 1);
  const PhAudioInputInfo mic = server.getInput("mic");
  EXPECT_TRUE(mic.open);
  EXPECT_TRUE(mic.duplex);
  EXPECT_EQ(mic.channels, 4);
  EXPECT_EQ(server.getOutputs().back().inputChannels, 4);

  for (int block = 0; block < 8; ++block) {
    auto &input = stage->input();
    input.assign(static_cast<size_t>(512) * 4, 0.0f);
    for (size_t f = 0; f < 512; ++f)
      input[f * 4 + 1] = 0.5f;
    stage->pump(512);
  }
  main->pump(64);
  EXPECT_NEAR(main->buffer()[0], 0.5f, 1e-4f);
  EXPECT_FALSE(bridge.isDirect());

  // The output going away takes the input with it, without leaving the
  // capture pointing at a link that is gone.
  server.setOutputDevices({});
  EXPECT_EQ(rack->asked.back(), PhAudioDirection::Capture)
      << "nothing plays on it now, so it is opened to record";
  EXPECT_FALSE(server.getInput("mic").duplex);
  EXPECT_TRUE(server.getInput("mic").open);
  bridge.close();
  EXPECT_EQ(rack->openCount(), 0);
}
