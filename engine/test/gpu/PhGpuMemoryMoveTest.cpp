#include <PhEngine.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A frame is recorded while other work is submitted -- a buffer uploaded in
// the middle of a frame submits its own command buffer. SDL's Vulkan backend
// compacts fragmented memory on a submit, moving textures to new images; done
// while a frame is being recorded, the frame still writes the old images and
// what it drew is lost. Catches SDL losing the patch that holds that off.
namespace {

constexpr int kSize = 256;
constexpr int kTextures = 48;

class PhGpuMemoryMove : public ::testing::Test {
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

  void submitEmpty() {
    auto cb = device->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    ASSERT_TRUE(cb->submit());
  }
};

bool PhGpuMemoryMove::_engineReady = false;

} // namespace

TEST_F(PhGpuMemoryMove, AFrameKeepsWhatItDrewWhenMemoryMovesMeanwhile) {
  // Every other texture freed: their memory is full of holes.
  std::vector<std::unique_ptr<PhGpuTexture>> textures;
  for (int i = 0; i < kTextures; ++i) {
    auto texture = device->newTexture();
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(kSize, kSize);
    texture->setUsage(PhGpuTextureUsage::Sampler |
                      PhGpuTextureUsage::ColorTarget);
    texture->setMipLevels(1);
    ASSERT_TRUE(texture->create());
    textures.push_back(std::move(texture));
  }
  for (int i = 0; i < kTextures; i += 2)
    textures[i].reset();
  for (int i = 0; i < 3; ++i)
    submitEmpty();

  auto frame = device->acquireCommandBuffer();
  ASSERT_TRUE(frame && frame->isValid());
  for (int i = 1; i < kTextures; i += 2) {
    PhGpuColorTargetInfo target;
    target.texture = textures[i].get();
    target.clearColor = PhColor(1.0f, 0.0f, 0.0f, 1.0f);
    ASSERT_TRUE(frame->beginRenderPass(&target, 1));
    frame->endRenderPass();
  }
  // Memory too big for any hole, and submits, while the frame is recorded.
  auto big = device->newBuffer();
  big->setType(PhGpuBufferType::Vertex);
  big->setSize(80u << 20);
  ASSERT_TRUE(big->create());
  for (int i = 0; i < 8; ++i)
    submitEmpty();
  ASSERT_TRUE(frame->submit());

  std::vector<uint8_t> pixels(kSize * kSize * 4);
  for (int i = 1; i < kTextures; i += 2) {
    auto cb = device->acquireCommandBuffer();
    ASSERT_TRUE(cb && cb->isValid());
    ASSERT_TRUE(textures[i]->download(*cb, pixels.data()));
    EXPECT_EQ(pixels[0], 255) << i;
    EXPECT_EQ(pixels[3], 255) << i;
  }
}
