#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhImage.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhOutputCompositor.hpp>
#include "PhNdiIdentity.hpp"
#include "PhNdiOutputTarget.hpp"
#include "PhNdiReceiver.hpp"
#include "PhNdiRuntime.hpp"
#include "PhNdiSources.hpp"

#include <chrono>

#include <gtest/gtest.h>
#if defined(__linux__)
#include <dirent.h>
#endif
#include <thread>
#include <vector>

// What can be checked here without another machine on the network: that the
// plugin answers honestly when the runtime is missing, and -- when it is
// present -- that a real sender appears on the network carrying the picture it
// was given. The second half is what proves the path end to end, because NDI's
// own discovery is the receiver.
namespace {

class PhantomNDITest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
  }
};

bool PhantomNDITest::_engineReady = false;

// How long a receiver is given to find the sender, and then to see a frame.
// Each wait ends the moment it is answered; the limit is for the slow case.
// On Windows the first frame came 2 s after connecting even with the address
// in hand (the SDK's own doing), where Linux and macOS take a frame or two:
// the 1.6 s these were once given failed there every time.
std::chrono::steady_clock::time_point deadline() {
  return std::chrono::steady_clock::now() + std::chrono::seconds(10);
}
bool before(std::chrono::steady_clock::time_point until) {
  return std::chrono::steady_clock::now() < until;
}

// A solid-colour sampleable texture to composite.
std::unique_ptr<PhGpuTexture> makeSource(PhGpuDevice &device, int w, int h,
                                         uint8_t r, uint8_t g, uint8_t b) {
  PhImage image;
  image.resize(w, h, PhImage::Format::RGBA8);
  auto *p = image.data();
  for (int i = 0; i < w * h; ++i) {
    p[i * 4 + 0] = r;
    p[i * 4 + 1] = g;
    p[i * 4 + 2] = b;
    p[i * 4 + 3] = 255;
  }
  auto texture = device.newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  texture->setUsage(PhGpuTextureUsage::Sampler);
  if (!texture->create())
    return nullptr;
  auto cb = device.acquireCommandBuffer();
  if (!cb || !texture->uploadFromImage(*cb, image))
    return nullptr;
  cb->submit();
  return texture;
}

#if defined(__linux__)
// The SDK's threads carry no name and no handle we hold, so counting is the
// only way to see them from here.
int liveThreads() {
  DIR *dir = opendir("/proc/self/task");
  if (!dir)
    return -1;
  int count = 0;
  while (const dirent *entry = readdir(dir))
    if (entry->d_name[0] != '.')
      ++count;
  closedir(dir);
  return count;
}

// Threads are joined asynchronously, so a count is only meaningful once it has
// had a moment to settle.
bool waitForThreads(int wanted) {
  for (int attempt = 0; attempt < 40; ++attempt) {
    if (liveThreads() <= wanted)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return false;
}
#endif

} // namespace

// A runtime that will not run here is a normal state, not a failure: the
// plugin must still load, and simply not offer the target.
TEST_F(PhantomNDITest, AvailabilityMatchesTheRuntime) {
  const bool available = PhNdiOutputTarget::available();
  EXPECT_EQ(available, PhNdiRuntime::available());
  if (!available)
    EXPECT_FALSE(PhNdiRuntime::error().empty())
        << "an unavailable runtime has to say why";
}

// A sender that cannot be created must say so rather than half-exist.
TEST_F(PhantomNDITest, OpenFailsWithoutRuntime) {
  if (PhNdiOutputTarget::available())
    GTEST_SKIP()
        << "runtime runs here; this covers the machine where it cannot";
  PhNdiOutputTarget target("Phantom Test", 1280, 720);
  EXPECT_FALSE(target.open());
}

// The whole path: composite a layer, read it back, send it, and let NDI's own
// discovery find the stream. If any link were broken -- surface, readback,
// sender -- no source would appear.
TEST_F(PhantomNDITest, SenderAppearsOnTheNetworkAndCarriesFrames) {
  if (!PhNdiOutputTarget::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  ASSERT_NE(gs->getDevice(), nullptr);
  auto *device = gs->getDevice();

  constexpr const char *kStreamName = "PhantomStudio Test Pattern";
  PhNdiOutputTarget target(kStreamName, 320, 180);
  ASSERT_TRUE(target.open());
  EXPECT_TRUE(target.caps().acceptsAudio) << "a stream carries sound too";

  auto source = makeSource(*device, 320, 180, 30, 200, 90);
  ASSERT_NE(source, nullptr);

  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();

  // The readback is pipelined, so the first present only primes it.
  for (int i = 0; i < 10; ++i) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  // Ask NDI to find it, the same way any receiver would.
  NDIlib_find_create_t findDesc;
  findDesc.show_local_sources = true;
  NDIlib_find_instance_t finder = NDIlib_find_create_v2(&findDesc);
  ASSERT_NE(finder, nullptr);

  bool found = false;
  for (int attempt = 0; attempt < 20 && !found; ++attempt) {
    NDIlib_find_wait_for_sources(finder, 500);
    uint32_t count = 0;
    const NDIlib_source_t *sources =
        NDIlib_find_get_current_sources(finder, &count);
    for (uint32_t i = 0; i < count; ++i)
      if (sources[i].p_ndi_name &&
          std::string(sources[i].p_ndi_name).find(kStreamName) !=
              std::string::npos)
        found = true;
    if (!found) {
      target.present(compositor, {layer});
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
  }
  NDIlib_find_destroy(finder);
  EXPECT_TRUE(found) << "the sender never appeared to NDI discovery";

  compositor.invalidate();
  target.close();
}

// The loop that proves both halves at once: send a known colour, receive it
// back through NDI's own discovery and transport, and look at the pixels.
//
// Nothing here is a stand-in. If the compositor, the readback, the sender, the
// receiver or the colour format were wrong, the picture that comes back would
// say so -- which no test of either half alone can.
TEST_F(PhantomNDITest, SentFrameComesBackThroughAReceiver) {
  if (!PhNdiOutputTarget::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  auto *device = gs->getDevice();
  ASSERT_NE(device, nullptr);

  constexpr const char *kStreamName = "PhantomStudio Loopback";
  PhNdiOutputTarget target(kStreamName, 320, 180);
  ASSERT_TRUE(target.open());

  // A colour with three different channels: a swapped red and blue would pass
  // a grey test and fail a viewer.
  auto source = makeSource(*device, 320, 180, 20, 130, 210);
  ASSERT_NE(source, nullptr);

  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();
  // Prime the pipelined readback so the sender has something to advertise
  // before the receiver goes looking.
  for (int i = 0; i < 5; ++i) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  // Discovery is asynchronous and never waited on, so acquiring is retried
  // while the sender keeps advertising itself.
  std::shared_ptr<PhNdiReceiver> receiver;
  for (const auto until = deadline(); !receiver && before(until);) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    receiver = PhNdiSources::acquire(kStreamName);
  }
  ASSERT_NE(receiver, nullptr) << "the sender was never discovered";

  PhVideoFrame frame;
  for (const auto until = deadline(); !frame.isValid() && before(until);) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    frame = receiver->acquireFrame();
  }
  ASSERT_TRUE(frame.isValid()) << "no frame arrived over NDI";
  ASSERT_TRUE(frame.isCpu()) << "a received frame is readable here";
  EXPECT_EQ(frame.width, 320);
  EXPECT_EQ(frame.height, 180);

  // A pooled frame hands out the same buffers over and over; holding this one
  // is what keeps the receiver from writing the pixels being checked.
  // Sample the middle, away from any edge the codec might treat differently.
  //
  // NDI is lossy -- SpeedHQ converts to YUV and subsamples chroma -- so what is
  // checked is that the colour survived, not that the bytes did. The tolerance
  // is wide enough for that conversion (blue, carrying the least luma, drifts
  // the most: 210 comes back as ~201) and far too narrow to miss the errors
  // worth catching. Swapped red and blue would land ~190 out, and a wrong
  // format would not resemble the colour at all.
  const auto *pixels = frame.planeData[0];
  const size_t middle =
      (static_cast<size_t>(frame.height / 2) * frame.width + frame.width / 2) *
      4;
  EXPECT_NEAR(pixels[middle + 0], 20, 16) << "red";
  EXPECT_NEAR(pixels[middle + 1], 130, 16) << "green";
  EXPECT_NEAR(pixels[middle + 2], 210, 16) << "blue";

  receiver.reset();
  PhNdiSources::collect();
  compositor.invalidate();
  target.close();
}

// The timecode a sender writes into its frames (a timecode device's, here a
// clock running from 10:00:00;00 at 29.97 drop-frame) comes off the receiver's
// frames as the same label -- what a Video Timecode device reads.
TEST_F(PhantomNDITest, TheTimecodeRidesTheStream) {
  if (!PhNdiOutputTarget::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  auto *device = gs->getDevice();
  ASSERT_NE(device, nullptr);

  auto clock = std::make_shared<PhTimecodeSensor>("Timecode", 8);
  PhTimecodeFrame start;
  start.stamp.hostTimeNs = PhFrameStamp::now();
  start.timecode = PhTimecode(10, 0, 0, 0, PhFrameRate::Fps_2997, true);
  clock->publish(start);

  constexpr const char *kStreamName = "PhantomStudio Timecode";
  PhNdiOutputTarget target(kStreamName, 160, 90);
  target.setFrameRate({30000, 1001});
  target.setTimecodeSource(clock);
  ASSERT_TRUE(target.open());
  auto source = makeSource(*device, 160, 90, 40, 80, 120);
  ASSERT_NE(source, nullptr);
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();

  std::shared_ptr<PhNdiReceiver> receiver;
  for (const auto until = deadline(); !receiver && before(until);) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    receiver = PhNdiSources::acquire(kStreamName);
  }
  ASSERT_NE(receiver, nullptr) << "the sender was never discovered";

  PhVideoFrame frame;
  for (const auto until = deadline(); !frame.timecode && before(until);) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    frame = receiver->acquireFrame();
  }
  ASSERT_TRUE(frame.timecode) << "no timecode on the received frames";
  EXPECT_EQ(frame.timecode->rate(), PhFrameRate::Fps_2997);
  EXPECT_TRUE(frame.timecode->isDropFrame());
  // Sent as the clock stood then; it arrived a little later.
  const auto expected = phTimecodeAt(*clock, frame.captureTimeNs);
  ASSERT_TRUE(expected);
  const int64_t late = expected->frame.timecode.toFrameNumber() -
                       frame.timecode->toFrameNumber();
  EXPECT_GE(late, 0) << frame.timecode->toString();
  EXPECT_LE(late, 6) << frame.timecode->toString();

  receiver.reset();
  PhNdiSources::collect();
  compositor.invalidate();
  target.close();
}

// A sender that closes and opens again, the way an output does when its
// settings change, comes back on another port when a second sender took its
// old one meanwhile. The SDK reconnects to the old address and shows the second
// sender's picture under the first one's name, for as long as both run (it
// did, 3 runs in 4, before PhNdiReceiver checked). What has to hold is that
// nothing of the second sender is ever shown, and the first is found again.
TEST_F(PhantomNDITest, AReceiverNeverShowsTheSenderThatTookItsPort) {
  if (!PhNdiOutputTarget::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();
  auto *device =
      PhEngine::getInstance().findSubsystem<PhGpuServer>()->getDevice();
  ASSERT_NE(device, nullptr);
  auto red = makeSource(*device, 320, 180, 200, 20, 20);
  auto blue = makeSource(*device, 320, 180, 20, 20, 200);
  ASSERT_TRUE(red && blue);
  PhOutputCompositor compositor;
  PhOutputFeed redLayer, blueLayer;
  redLayer.texture = red.get();
  blueLayer.texture = blue.get();

  constexpr const char *kStreamName = "PhantomStudio Wanderer";
  auto first = std::make_unique<PhNdiOutputTarget>(kStreamName, 320, 180);
  ASSERT_TRUE(first->open());
  std::shared_ptr<PhNdiReceiver> receiver;
  for (const auto until = deadline(); !receiver && before(until);) {
    first->present(compositor, {redLayer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    receiver = PhNdiSources::acquire(kStreamName);
  }
  ASSERT_NE(receiver, nullptr) << "the sender was never discovered";
  for (const auto until = deadline();
       !receiver->frameCount() && before(until);) {
    first->present(compositor, {redLayer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }
  ASSERT_GT(receiver->frameCount(), 0u) << "no frame arrived over NDI";

  first->close();
  first.reset();
  // Opened first, so it gets the port just let go of.
  PhNdiOutputTarget squatter("PhantomStudio Squatter", 320, 180);
  ASSERT_TRUE(squatter.open());
  PhNdiOutputTarget second(kStreamName, 320, 180);
  ASSERT_TRUE(second.open());

  int blueFrames = 0, redFrames = 0;
  uint64_t looked = receiver->frameCount();
  // At least long enough to see the wrong picture settle in, had it been let
  // through; then until the right one is back.
  const auto atLeast =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  const auto atMost = deadline();
  while (before(atMost) && (before(atLeast) || redFrames == 0)) {
    second.present(compositor, {redLayer});
    squatter.present(compositor, {blueLayer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    if (receiver->frameCount() == looked)
      continue;
    looked = receiver->frameCount();
    const PhVideoFrame frame = receiver->acquireFrame();
    const size_t middle = (static_cast<size_t>(frame.height / 2) * frame.width +
                           frame.width / 2) *
                          4;
    const uint8_t *pixel = frame.planeData[0] + middle;
    blueFrames += pixel[2] > 128;
    redFrames += pixel[0] > 128;
  }
  EXPECT_EQ(blueFrames, 0) << "the other sender's picture was shown";
  EXPECT_GT(redFrames, 0) << "the sender was not found again";

  receiver.reset();
  PhNdiSources::collect();
  compositor.invalidate();
}

// A sender back on the port it had: nothing to tell apart, so the receiver
// takes it up again rather than waiting on discovery for good.
TEST_F(PhantomNDITest, AReceiverTakesUpItsSenderBackInPlace) {
  if (!PhNdiOutputTarget::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();
  auto *device =
      PhEngine::getInstance().findSubsystem<PhGpuServer>()->getDevice();
  ASSERT_NE(device, nullptr);
  auto source = makeSource(*device, 320, 180, 200, 20, 20);
  ASSERT_NE(source, nullptr);
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();

  constexpr const char *kStreamName = "PhantomStudio Returner";
  auto first = std::make_unique<PhNdiOutputTarget>(kStreamName, 320, 180);
  ASSERT_TRUE(first->open());
  std::shared_ptr<PhNdiReceiver> receiver;
  for (const auto until = deadline(); !receiver && before(until);) {
    first->present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    receiver = PhNdiSources::acquire(kStreamName);
  }
  ASSERT_NE(receiver, nullptr) << "the sender was never discovered";
  for (const auto until = deadline();
       !receiver->frameCount() && before(until);) {
    first->present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }
  ASSERT_GT(receiver->frameCount(), 0u) << "no frame arrived over NDI";

  first->close();
  first.reset();
  PhNdiOutputTarget second(kStreamName, 320, 180);
  ASSERT_TRUE(second.open());
  const uint64_t seen = receiver->frameCount();
  for (const auto until = deadline();
       receiver->frameCount() <= seen && before(until);) {
    second.present(compositor, {layer});
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }
  EXPECT_GT(receiver->frameCount(), seen)
      << "the sender was not taken up again";

  receiver.reset();
  PhNdiSources::collect();
  compositor.invalidate();
}

// What a sender says of itself comes back as the same name, whatever it holds.
TEST(PhNdiIdentity, ANameComesBackAsItWasSaid) {
  for (const std::string name :
       {"MACHINE (Stream)", "A & B \"quoted\" <tag>", "&amp; already"}) {
    const auto said = phNdiIdentityName(phNdiIdentityMetadata(name));
    ASSERT_TRUE(said) << name;
    EXPECT_EQ(*said, name);
  }
  EXPECT_FALSE(phNdiIdentityName("<ndi_product long_name=\"x\"/>"));
}

#if defined(__linux__)
// ⚠️ Discovery is a thread inside the SDK (mDNS -- avahi on Linux), and the
// finder that owns it belongs to no object, so nothing was ever destroying it.
// The module is unmapped moments later at shutdown, and that thread went on
// running code that no longer existed: the editor died with SIGSEGV every time
// it was closed, in a stack made entirely of unmapped addresses.
//
// So what has to hold is not "the finder was freed" but "the thread is gone",
// which is what this counts.
TEST_F(PhantomNDITest, DiscoveryLeavesNoThreadBehind) {
  if (!PhNdiRuntime::available())
    GTEST_SKIP() << "NDI unavailable: " << PhNdiRuntime::error();

  PhNdiSources::collect();
  PhNdiSources::shutdown();
  const int baseline = liveThreads();
  ASSERT_GT(baseline, 0) << "/proc/self/task unreadable";

  PhNdiSources::available(); // asking is what creates the finder
  bool started = false;
  for (int attempt = 0; attempt < 40 && !started; ++attempt) {
    started = liveThreads() > baseline;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if (!started)
    GTEST_SKIP() << "discovery started no thread here; nothing to hand back";

  PhNdiSources::shutdown();
  EXPECT_TRUE(waitForThreads(baseline))
      << "discovery is still running after shutdown(): " << liveThreads()
      << " threads, " << baseline << " before it started";

  // Closing the runtime is the other half, and it must leave the plugin able
  // to start over -- an engine that finalizes and initializes again reloads
  // this module rather than making a new process.
  PhNdiRuntime::shutdown();
  EXPECT_TRUE(PhNdiRuntime::available()) << PhNdiRuntime::error();
}
#endif
