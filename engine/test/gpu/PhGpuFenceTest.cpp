#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuFence.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// What a scene step waits on so it never runs more than a couple of steps
// ahead of the GPU (PhSceneRuntime): a submission's fence, which must say the
// work has run once waited for, and be safe to drop unwaited.
namespace {

constexpr int kSize = 16;

class PhGpuFenceTest : public ::testing::Test {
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
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    device = gs ? gs->getDevice() : nullptr;
    if (!device)
      GTEST_SKIP() << "no GPU device";
  }

  PhGpuDevice *device = nullptr;

  std::unique_ptr<PhGpuTexture> makeTexture() {
    auto texture = device->newTexture();
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(kSize, kSize);
    texture->setUsage(PhGpuTextureUsage::Sampler);
    texture->setMipLevels(1);
    EXPECT_TRUE(texture->create());
    return texture;
  }

  // Upload one byte value everywhere, cycled like a video frame, and hand
  // back the submission's fence.
  std::unique_ptr<PhGpuFence> upload(PhGpuTexture &texture, uint8_t level) {
    PhImage image(kSize, kSize, PhPixelFormat::RGBA8);
    std::fill_n(image.data(), image.totalBytes(), level);
    auto cb = device->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    EXPECT_TRUE(texture.uploadFromImage(*cb, image, /*cycle=*/true));
    auto fence = cb->submitAndAcquireFence();
    EXPECT_FALSE(cb->isValid()) << "a submitted command buffer is SDL's again";
    return fence;
  }

  uint8_t readBack(PhGpuTexture &texture) {
    std::vector<uint8_t> pixels(kSize * kSize * 4);
    auto cb = device->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    EXPECT_TRUE(texture.download(*cb, pixels.data()));
    return pixels[0];
  }
};

bool PhGpuFenceTest::_engineReady = false;

} // namespace

TEST_F(PhGpuFenceTest, WaitedForMeansTheWorkHasRun) {
  auto texture = makeTexture();
  auto fence = upload(*texture, 70);
  ASSERT_TRUE(fence && fence->isValid());
  fence->wait();
  EXPECT_FALSE(fence->isValid());
  EXPECT_TRUE(fence->isSignaled()) << "nothing is left to wait for";
  fence->wait(); // a no-op the second time
  EXPECT_EQ(readBack(*texture), 70);
}

TEST_F(PhGpuFenceTest, AnEmptySubmissionMarksWhatWentBefore) {
  // How a step marks its end: nothing of its own, behind all of the step's.
  auto texture = makeTexture();
  upload(*texture, 90);
  auto cb = device->acquireCommandBuffer();
  ASSERT_TRUE(cb && cb->isValid());
  auto marker = cb->submitAndAcquireFence();
  ASSERT_TRUE(marker);
  marker->wait();
  EXPECT_EQ(readBack(*texture), 90);
}

TEST_F(PhGpuFenceTest, ABoundedQueueKeepsUpOverManyFrames) {
  // The scene runtime's pattern: never more than two in flight, the oldest
  // waited for first. Dropped fences wait on their way out as well, so none
  // goes back to SDL before its submission has run.
  auto texture = makeTexture();
  std::deque<std::unique_ptr<PhGpuFence>> inFlight;
  for (int frame = 0; frame < 120; ++frame) {
    while (inFlight.size() >= 2) {
      inFlight.front()->wait();
      inFlight.pop_front();
    }
    inFlight.push_back(upload(*texture, static_cast<uint8_t>(frame)));
    ASSERT_TRUE(inFlight.back());
  }
  inFlight.clear();
  EXPECT_EQ(readBack(*texture), 119);
}
