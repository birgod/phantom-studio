#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <output/PhReadbackOutputTarget.hpp>
#include <render/PhOutputCompositor.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// What NDI, WebRTC and the streaming outputs share: layers composited into an
// offscreen texture, read back, and handed with the bus's sound to a thread of
// the output's own. A stand-in subclass records what reaches it.
namespace {

using namespace std::chrono_literals;

class Recorder : public PhReadbackOutputTarget {
public:
  Recorder(int w, int h) : PhReadbackOutputTarget("PhReadbackTest", w, h) {}
  ~Recorder() override { close(); }

  std::atomic<bool> wantPictures{true};
  std::atomic<bool> failOpen{false};
  bool hdrCapable = false;
  std::atomic<int> opened{0};
  std::atomic<int> closed{0};
  std::atomic<int> frames{0};
  std::atomic<long> audioFrames{0};
  std::atomic<bool> onSenderThread{true};
  std::thread::id mainThread = std::this_thread::get_id();

  std::mutex mutex;
  std::vector<uint8_t> lastPixel; // the centre one, RGBA8 or an RGB10A2 word
  std::vector<float> lastAudio;

  using PhReadbackOutputTarget::frameRate;
  using PhReadbackOutputTarget::isOpen;

private:
  bool openOutput() override {
    ++opened;
    return !failOpen;
  }
  void closeOutput() override { ++closed; }
  bool carriesHdr() const override { return hdrCapable; }
  void sendVideo(const uint8_t *rgba, int w, int h) override {
    if (std::this_thread::get_id() == mainThread)
      onSenderThread = false;
    std::lock_guard lock(mutex);
    const uint8_t *p = rgba + (static_cast<size_t>(h / 2) * w + w / 2) * 4;
    lastPixel.assign(p, p + 4);
    ++frames;
  }
  void sendAudio(const float *interleaved, int n, int channels, int) override {
    std::lock_guard lock(mutex);
    lastAudio.assign(interleaved,
                     interleaved + static_cast<size_t>(n) * channels);
    audioFrames += n;
  }
  bool wanted() const override { return wantPictures; }
};

class PhReadbackOutputTargetTest : public ::testing::Test {
protected:
  static bool _engineReady;
  PhGpuDevice *_device = nullptr;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    _device = gs->getDevice();
    ASSERT_NE(_device, nullptr);
  }

  std::unique_ptr<PhGpuTexture> solid(int w, int h, uint8_t r, uint8_t g,
                                      uint8_t b) {
    PhImage image;
    image.resize(w, h, PhImage::Format::RGBA8);
    for (int i = 0; i < w * h; ++i) {
      image.data()[i * 4 + 0] = r;
      image.data()[i * 4 + 1] = g;
      image.data()[i * 4 + 2] = b;
      image.data()[i * 4 + 3] = 255;
    }
    auto texture = _device->newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(w, h);
    texture->setUsage(PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return nullptr;
    auto cb = _device->acquireCommandBuffer();
    if (!cb || !texture->uploadFromImage(*cb, image))
      return nullptr;
    cb->submit();
    return texture;
  }

  // Presents until `done` or the time runs out; the readback is pipelined, so
  // the first presents only prime it.
  template <typename Done>
  bool presentUntil(Recorder &target, PhOutputCompositor &compositor,
                    PhOutputFeed layer, Done done,
                    std::chrono::milliseconds limit = 3000ms) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
      target.present(compositor, {layer});
      if (done())
        return true;
      std::this_thread::sleep_for(10ms);
    }
    return done();
  }
};

bool PhReadbackOutputTargetTest::_engineReady = false;

} // namespace

TEST_F(PhReadbackOutputTargetTest, CompositedPicturesReachTheSenderThread) {
  auto source = solid(64, 36, 30, 200, 90);
  ASSERT_NE(source, nullptr);
  Recorder target(64, 36);
  EXPECT_TRUE(target.caps().acceptsAudio);
  EXPECT_FALSE(target.caps().requiresMainThread);
  ASSERT_TRUE(target.open());
  EXPECT_EQ(target.opened, 1);
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();
  EXPECT_TRUE(presentUntil(target, compositor, layer,
                           [&] { return target.frames >= 5; }));
  EXPECT_TRUE(target.onSenderThread)
      << "sendVideo ran on the presenting thread";
  {
    std::lock_guard lock(target.mutex);
    ASSERT_EQ(target.lastPixel.size(), 4u);
    EXPECT_NEAR(target.lastPixel[0], 30, 2);
    EXPECT_NEAR(target.lastPixel[1], 200, 2);
    EXPECT_NEAR(target.lastPixel[2], 90, 2);
  }
  target.close();
  EXPECT_EQ(target.closed, 1);
  EXPECT_FALSE(target.isOpen());
  const int after = target.frames;
  target.present(compositor, {layer}); // closed: nothing happens
  EXPECT_EQ(target.frames, after);
  compositor.invalidate();
}

// A stream carries SDR whatever its device asks for, and says so: the picture
// is not encoded for a receiver that would take it for SDR anyway.
TEST_F(PhReadbackOutputTargetTest, AnHdrRequestIsSentAsSdr) {
  auto source = solid(64, 36, 30, 200, 90);
  ASSERT_NE(source, nullptr);
  Recorder target(64, 36);
  target.setOutputColor(PhOutputColor::Pq);
  ASSERT_TRUE(target.open());
  EXPECT_EQ(target.signalColor(), PhColorSpace{});
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();
  EXPECT_TRUE(presentUntil(target, compositor, layer,
                           [&] { return target.frames >= 1; }));
  {
    std::lock_guard lock(target.mutex);
    ASSERT_EQ(target.lastPixel.size(), 4u);
    EXPECT_NEAR(target.lastPixel[0], 30, 2);
    EXPECT_NEAR(target.lastPixel[1], 200, 2);
    EXPECT_NEAR(target.lastPixel[2], 90, 2);
  }
  target.close();
}

// One whose signal can carry HDR (an HEVC Main 10 stream) gets the picture
// encoded for it, ten bits a channel: SDR white lands on reference white.
TEST_F(PhReadbackOutputTargetTest, AnHdrCapableTargetGetsTenBitPq) {
  auto source = solid(64, 36, 255, 255, 255);
  ASSERT_NE(source, nullptr);
  Recorder target(64, 36);
  target.hdrCapable = true;
  target.setOutputColor(PhOutputColor::Pq);
  ASSERT_TRUE(target.open());
  EXPECT_EQ(target.signalColor(), phOutputColorSpace(PhOutputColor::Pq));
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();
  EXPECT_TRUE(presentUntil(target, compositor, layer,
                           [&] { return target.frames >= 1; }));
  {
    std::lock_guard lock(target.mutex);
    ASSERT_EQ(target.lastPixel.size(), 4u);
    uint32_t word = 0;
    std::memcpy(&word, target.lastPixel.data(), 4);
    // 203 cd/m2 in PQ is 0.5806 of full scale.
    EXPECT_NEAR(static_cast<int>(word & 0x3ff), 594, 4);
    EXPECT_NEAR(static_cast<int>((word >> 10) & 0x3ff), 594, 4);
    EXPECT_NEAR(static_cast<int>((word >> 20) & 0x3ff), 594, 4);
  }
  target.close();
  compositor.invalidate();

  // The same target asked for SDR sends SDR again.
  target.setOutputColor(PhOutputColor::Sdr);
  ASSERT_TRUE(target.open());
  EXPECT_EQ(target.signalColor(), PhColorSpace{});
  const int before = target.frames;
  EXPECT_TRUE(presentUntil(target, compositor, layer,
                           [&] { return target.frames >= before + 1; }));
  {
    std::lock_guard lock(target.mutex);
    ASSERT_EQ(target.lastPixel.size(), 4u);
    EXPECT_NEAR(target.lastPixel[0], 255, 2);
    EXPECT_NEAR(target.lastPixel[3], 255, 2);
  }
  target.close();
  compositor.invalidate();
}

TEST_F(PhReadbackOutputTargetTest, NothingIsCompositedWhileUnwanted) {
  auto source = solid(32, 32, 255, 0, 0);
  ASSERT_NE(source, nullptr);
  Recorder target(32, 32);
  target.wantPictures = false;
  ASSERT_TRUE(target.open());
  PhOutputCompositor compositor;
  PhOutputFeed layer;
  layer.texture = source.get();
  for (int i = 0; i < 20; ++i) {
    target.present(compositor, {layer});
    std::this_thread::sleep_for(5ms);
  }
  EXPECT_EQ(target.frames, 0);
  target.wantPictures = true;
  EXPECT_TRUE(presentUntil(target, compositor, layer,
                           [&] { return target.frames > 0; }));
  target.close();
  compositor.invalidate();
}

TEST_F(PhReadbackOutputTargetTest, TheBusSoundIsDrainedOnTheSenderThread) {
  PhAudioTap tap(48000, 2, 1.0);
  std::vector<float> block(480 * 2);
  for (size_t i = 0; i < block.size(); ++i)
    block[i] = (i % 2) ? -0.25f : 0.5f;
  Recorder target(16, 16);
  target.setAudioTap(&tap);
  ASSERT_TRUE(target.open());
  for (int i = 0; i < 10; ++i)
    tap.write(block.data(), 480, 2);
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (target.audioFrames < 4800 &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(10ms);
  EXPECT_EQ(target.audioFrames, 4800);
  {
    std::lock_guard lock(target.mutex);
    ASSERT_GE(target.lastAudio.size(), 2u);
    EXPECT_FLOAT_EQ(target.lastAudio[0], 0.5f);
    EXPECT_FLOAT_EQ(target.lastAudio[1], -0.25f);
  }
  target.setAudioTap(nullptr); // parks the sender: the tap may go now
  target.close();
}

TEST_F(PhReadbackOutputTargetTest, AFailedOpenStaysClosedAndTheRateIsKept) {
  Recorder target(16, 16);
  EXPECT_EQ(target.frameRate().numerator, 30);
  target.setFrameRate({60000, 1001});
  EXPECT_EQ(target.frameRate().numerator, 60000);
  EXPECT_EQ(target.frameRate().denominator, 1001);
  target.setFrameRate({0, 1}); // not a rate: ignored
  EXPECT_EQ(target.frameRate().numerator, 60000);
  target.failOpen = true;
  EXPECT_FALSE(target.open());
  EXPECT_FALSE(target.isOpen());
  target.close();
  EXPECT_EQ(target.closed, 0) << "nothing was opened, so nothing is closed";
}
