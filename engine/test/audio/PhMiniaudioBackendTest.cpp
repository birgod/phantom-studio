// The builtin device layer, exercised on the library's own hardware-free host.
//
// Unlike PhNullAudioBackend, which a test pumps by hand, this one runs a real
// audio thread on a timer. That is the part worth testing here: that a stream
// opened through PhMiniaudioBackend calls back at the width it reports, from
// its first block, and stops when the device goes away.

#include <audio/device/PhAudioBackend.hpp>
#include <audio/device/PhMiniaudioBackend.hpp>

#include <atomic>
#include <chrono>
#include <set>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

struct Probe : public PhAudioCallback {
  std::atomic<int> calls{0};
  std::atomic<int> channels{0};
  std::atomic<bool> sawInput{false};
  std::atomic<bool> sawOutput{false};

  std::atomic<int> inputChannels{0};
  std::atomic<bool> together{false};

  void processAudio(const PhAudioBlock &block) override {
    channels = block.output ? block.outputChannels : block.inputChannels;
    inputChannels = block.inputChannels;
    sawInput = sawInput || block.input != nullptr;
    sawOutput = sawOutput || block.output != nullptr;
    together = together || (block.input && block.output);
    // Touch every sample the block claims to have. A width that overstated the
    // buffer is what this would trip over under a sanitizer.
    float heard = 0.0f;
    if (block.input)
      for (int i = 0; i < block.frames * block.inputChannels; ++i)
        heard += block.input[i];
    if (block.output)
      for (int i = 0; i < block.frames * block.outputChannels; ++i)
        block.output[i] = heard * 0.0f;
    ++calls;
  }

  bool waitForCalls(int count) const {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (calls < count && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return calls >= count;
  }
};

PhAudioDeviceDesc
describe(PhAudioCallback &callback, int channels,
         PhAudioDirection direction = PhAudioDirection::Playback) {
  PhAudioDeviceDesc desc;
  desc.direction = direction;
  desc.format.channels = channels;
  desc.callback = &callback;
  return desc;
}

} // namespace

TEST(PhMiniaudioBackendTest, TheHardwareFreeHostIsNeverPickedOnItsOwn) {
  PhMiniaudioBackend backend;
  EXPECT_NE(backend.displayName(), "Null")
      << "a machine with no sound card must end up with no device";
}

TEST(PhMiniaudioBackendTest, AnUnknownHostOpensNothing) {
  PhMiniaudioBackend backend("no such host");
  Probe probe;
  EXPECT_TRUE(backend.displayName().empty());
  EXPECT_TRUE(backend.enumerateDevices(PhAudioDirection::Playback).empty());
  EXPECT_EQ(backend.openDevice(describe(probe, 2)), nullptr);
}

TEST(PhMiniaudioBackendTest, DeviceIdsAreTheSameEveryTimeTheyAreAsked) {
  PhMiniaudioBackend backend("null");
  const auto first = backend.enumerateDevices(PhAudioDirection::Playback);
  const auto second = backend.enumerateDevices(PhAudioDirection::Playback);
  ASSERT_FALSE(first.empty());
  ASSERT_EQ(first.size(), second.size());

  std::set<std::string> ids;
  int defaults = 0;
  for (size_t i = 0; i < first.size(); ++i) {
    EXPECT_FALSE(first[i].id.empty()) << "empty is reserved for the default";
    EXPECT_EQ(first[i].id, second[i].id);
    ids.insert(first[i].id);
    defaults += first[i].isDefault ? 1 : 0;
  }
  EXPECT_EQ(ids.size(), first.size()) << "an id names one device";
  EXPECT_EQ(defaults, 1);
}

TEST(PhMiniaudioBackendTest, AStreamCallsBackOnItsOwnThreadUntilItIsDestroyed) {
  PhMiniaudioBackend backend("null");
  Probe probe;
  auto device = backend.openDevice(describe(probe, 2));
  ASSERT_NE(device, nullptr);
  EXPECT_TRUE(device->isOpen());
  EXPECT_FALSE(device->name().empty());
  EXPECT_GT(device->format().sampleRate, 0);

  ASSERT_TRUE(probe.waitForCalls(3)) << "nobody pumps this one";
  EXPECT_TRUE(probe.sawOutput);
  EXPECT_FALSE(probe.sawInput) << "a playback device has no input";
  EXPECT_EQ(probe.channels, device->format().channels);

  device.reset();
  const int after = probe.calls;
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  EXPECT_EQ(probe.calls, after) << "destroying the device stops the callback";
}

// Hardware has the channels it has. The device opens all of them and says how
// many; what was asked for is a width for devices that have none of their own.
TEST(PhMiniaudioBackendTest, ADeviceIsAsWideAsItsHardwareWhateverWasAsked) {
  PhMiniaudioBackend backend("null");
  const auto listed = backend.enumerateDevices(PhAudioDirection::Playback);
  ASSERT_FALSE(listed.empty());

  for (int asked : {1, 64}) {
    Probe probe;
    auto device = backend.openDevice(describe(probe, asked));
    ASSERT_NE(device, nullptr);
    EXPECT_NE(device->format().channels, asked);
    EXPECT_GT(device->format().channels, 0);

    // The block says so too, from the first one -- which arrives before the
    // caller has a device to ask.
    ASSERT_TRUE(probe.waitForCalls(1));
    EXPECT_EQ(probe.channels, device->format().channels)
        << "asked for " << asked;
  }
}

TEST(PhMiniaudioBackendTest, ADeviceThatIsNotAttachedIsNotOpened) {
  PhMiniaudioBackend backend("null");
  Probe probe;
  PhAudioDeviceDesc desc = describe(probe, 2);
  desc.deviceId = "an interface left at the venue";
  EXPECT_EQ(backend.openDevice(desc), nullptr)
      << "a backend opens what it was asked for or nothing; choosing another "
         "device is the server's decision";
}

TEST(PhMiniaudioBackendTest, ADeviceOpensByTheIdItWasListedUnder) {
  PhMiniaudioBackend backend("null");
  const auto devices = backend.enumerateDevices(PhAudioDirection::Playback);
  ASSERT_FALSE(devices.empty());

  Probe probe;
  PhAudioDeviceDesc desc = describe(probe, 2);
  desc.deviceId = devices.front().id;
  auto device = backend.openDevice(desc);
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(device->name(), devices.front().name);
}

TEST(PhMiniaudioBackendTest, ACaptureStreamHandsInputToTheCallback) {
  PhMiniaudioBackend backend("null");
  Probe probe;
  auto device =
      backend.openDevice(describe(probe, 2, PhAudioDirection::Capture));
  ASSERT_NE(device, nullptr);
  ASSERT_TRUE(probe.waitForCalls(2));
  EXPECT_TRUE(probe.sawInput);
  EXPECT_FALSE(probe.sawOutput) << "a capture device has no output";
}

TEST(PhMiniaudioBackendTest, OneDeviceOpenBothWaysIsOneCallback) {
  PhMiniaudioBackend backend("null");
  const auto devices = backend.enumerateDevices(PhAudioDirection::Duplex);
  ASSERT_FALSE(devices.empty())
      << "the hardware-free device plays and records under one id";

  Probe probe;
  PhAudioDeviceDesc desc = describe(probe, 2, PhAudioDirection::Duplex);
  desc.deviceId = devices.front().id;
  auto device = backend.openDevice(desc);
  ASSERT_NE(device, nullptr);
  EXPECT_GT(device->inputChannels(), 0);
  ASSERT_TRUE(probe.waitForCalls(2));
  EXPECT_TRUE(probe.together) << "what it records and what it plays, at once";
  EXPECT_EQ(probe.channels, device->format().channels);
  EXPECT_EQ(probe.inputChannels, device->inputChannels());
}

// PulseAudio and WASAPI name a card's two halves apart, and stream them
// apart: nothing there is one device both ways, so nothing opens as one.
TEST(PhMiniaudioBackendTest, TwoIdsAreTwoDevices) {
  PhMiniaudioBackend backend;
  if (backend.displayName() != "PulseAudio" &&
      backend.displayName() != "WASAPI")
    GTEST_SKIP() << "host is \"" << backend.displayName() << "\"";
  EXPECT_TRUE(backend.enumerateDevices(PhAudioDirection::Duplex).empty());

  const auto playing = backend.enumerateDevices(PhAudioDirection::Playback);
  if (playing.empty())
    GTEST_SKIP() << "no playback device";
  Probe probe;
  PhAudioDeviceDesc desc = describe(probe, 2, PhAudioDirection::Duplex);
  desc.deviceId = playing.front().id;
  EXPECT_EQ(backend.openDevice(desc), nullptr)
      << "refused before anything is opened, so the server can open the two "
         "directions apart";
  EXPECT_EQ(probe.calls, 0);
}

TEST(PhMiniaudioBackendTest, ADeviceOutlivesTheBackendThatOpenedIt) {
  Probe probe;
  std::unique_ptr<PhAudioDevice> device;
  {
    PhMiniaudioBackend backend("null");
    device = backend.openDevice(describe(probe, 2));
  }
  ASSERT_NE(device, nullptr);
  const int before = probe.calls;
  EXPECT_TRUE(probe.waitForCalls(before + 2))
      << "a microphone resource may still hold one when the server is gone";
}
