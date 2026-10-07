// The builtin device layer, exercised on the library's own hardware-free host.
//
// Unlike PhNullAudioBackend, which a test pumps by hand, this one runs a real
// audio thread on a timer. That is the part worth testing here: that a stream
// opened through PhMiniaudioBackend calls back at the width it reports, from
// its first block, and stops when the device goes away.

#include <PhAudioBackend.hpp>
#include <PhMiniaudioBackend.hpp>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <set>
#include <thread>
#include <vector>

namespace {

struct Probe : public PhAudioCallback {
  std::atomic<int> calls{0};
  std::atomic<int> channels{0};
  std::atomic<bool> sawInput{false};
  std::atomic<bool> sawOutput{false};

  void processAudio(const float *input, float *output, int frames,
                    int width) override {
    channels = width;
    sawInput = sawInput || input != nullptr;
    sawOutput = sawOutput || output != nullptr;
    // Touch every sample the block claims to have. A width that overstated the
    // buffer is what this would trip over under a sanitizer.
    if (output)
      for (int i = 0; i < frames * width; ++i)
        output[i] = 0.0f;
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

TEST(PhAudioChannelsTest, ANarrowMixLandsOnTheFirstChannelsAndLeavesTheRest) {
  const std::vector<float> stereo = {1.0f, 2.0f, 3.0f, 4.0f}; // 2 frames
  std::vector<float> quad(8, 9.0f);
  phCopyAudioChannels(stereo.data(), 2, quad.data(), 4, 2);
  EXPECT_EQ(quad, (std::vector<float>{1.0f, 2.0f, 9.0f, 9.0f, //
                                      3.0f, 4.0f, 9.0f, 9.0f}))
      << "channel i goes to channel i; nothing is spread to fill the others";
}

TEST(PhAudioChannelsTest, AWideSourceLosesWhatTheDestinationHasNoRoomFor) {
  const std::vector<float> quad = {1.0f, 2.0f, 3.0f, 4.0f, //
                                   5.0f, 6.0f, 7.0f, 8.0f};
  std::vector<float> stereo(4, 0.0f);
  phCopyAudioChannels(quad.data(), 4, stereo.data(), 2, 2);
  EXPECT_EQ(stereo, (std::vector<float>{1.0f, 2.0f, 5.0f, 6.0f}))
      << "dropped, not folded down";
}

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

TEST(PhMiniaudioBackendTest, TheMixIsNeverWiderThanTheHardware) {
  PhMiniaudioBackend backend("null");
  const auto devices = backend.enumerateDevices(PhAudioDirection::Playback);
  Probe probe;
  auto device = backend.openDevice(describe(probe, 64));
  ASSERT_NE(device, nullptr);
  EXPECT_LT(device->format().channels, 64)
      << "format() reports what the device has, not what was asked for";

  // The block says so too, from the first one -- which arrives before the
  // caller has a device to ask.
  ASSERT_TRUE(probe.waitForCalls(1));
  EXPECT_EQ(probe.channels, device->format().channels);
}

TEST(PhMiniaudioBackendTest, AMixNarrowerThanTheHardwareKeepsItsOwnWidth) {
  PhMiniaudioBackend backend("null");
  Probe probe;
  auto device = backend.openDevice(describe(probe, 1));
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(device->format().channels, 1);
  ASSERT_TRUE(probe.waitForCalls(2));
  EXPECT_EQ(probe.channels, 1)
      << "the callback mixes one channel; the device edge places it";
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
