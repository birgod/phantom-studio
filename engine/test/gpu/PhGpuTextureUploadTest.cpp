#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A texture that is uploaded into again and again -- a video frame, a camera --
// keeps its upload staging buffer and cycles it rather than creating one per
// frame. What that must not change is what ends up in the texture: every
// upload lands, including ones issued back to back while the previous copy has
// not run yet.
namespace {

constexpr int kSize = 16;

class PhGpuTextureUpload : public ::testing::Test {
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

  // Upload one byte value everywhere and submit without waiting, the way a
  // video frame is.
  void upload(PhGpuTexture &texture, uint8_t level) {
    PhImage image(kSize, kSize, PhPixelFormat::RGBA8);
    std::fill_n(image.data(), image.totalBytes(), level);
    auto cb = device->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    ASSERT_TRUE(texture.uploadFromImage(*cb, image));
    ASSERT_TRUE(cb->submit());
  }

  uint8_t readBack(PhGpuTexture &texture) {
    std::vector<uint8_t> pixels(kSize * kSize * 4);
    auto cb = device->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    EXPECT_TRUE(texture.download(*cb, pixels.data()));
    return pixels[0];
  }
};

bool PhGpuTextureUpload::_engineReady = false;

} // namespace

TEST_F(PhGpuTextureUpload, EveryReuploadLands) {
  auto texture = makeTexture();
  // The first upload is a one-off; from the second on the buffer is kept.
  upload(*texture, 10);
  EXPECT_EQ(readBack(*texture), 10);
  upload(*texture, 20);
  EXPECT_EQ(readBack(*texture), 20);
  upload(*texture, 30);
  EXPECT_EQ(readBack(*texture), 30);
}

TEST_F(PhGpuTextureUpload, BackToBackReuploadsKeepTheLastOne) {
  auto texture = makeTexture();
  // Nothing waits in between, so the kept buffer is mapped again while earlier
  // copies out of it are still queued: cycling is what keeps them apart.
  for (uint8_t level = 40; level <= 120; level += 20)
    upload(*texture, level);
  EXPECT_EQ(readBack(*texture), 120);
}
