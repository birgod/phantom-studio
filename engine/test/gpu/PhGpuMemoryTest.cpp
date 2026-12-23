#include <PhEngine.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuMemory.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <cstdint>

#include <gtest/gtest.h>

namespace {

class PhGpuMemoryTest : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    device = gs ? gs->device() : nullptr;
    if (!device)
      GTEST_SKIP() << "no GPU device";
    textures = PhGpuMemory::textureBytes();
    buffers = PhGpuMemory::bufferBytes();
  }

  uint64_t moreTextures() const {
    return PhGpuMemory::textureBytes() - textures;
  }
  uint64_t moreBuffers() const { return PhGpuMemory::bufferBytes() - buffers; }

  PhGpuDevice *device = nullptr;
  uint64_t textures = 0;
  uint64_t buffers = 0;
};

bool PhGpuMemoryTest::_engineReady = false;

} // namespace

TEST_F(PhGpuMemoryTest, ATextureCountsWithItsLevelsAndSamples) {
  auto texture = device->newTexture();
  texture->setSize(64, 32);
  EXPECT_EQ(moreTextures(), 0u) << "counted before it was made";
  ASSERT_TRUE(texture->create());
  EXPECT_EQ(moreTextures(), 64u * 32u * 4u);

  auto levels = device->newTexture();
  levels->setSize(8, 8);
  levels->setMipLevels(4);
  ASSERT_TRUE(levels->create());
  EXPECT_EQ(moreTextures(), 64u * 32u * 4u + (64u + 16u + 4u + 1u) * 4u);
  levels.reset();

  auto samples = device->newTexture();
  samples->setSize(16, 16);
  samples->setUsage(PhGpuTextureUsage::ColorTarget);
  samples->setSampleCount(PhGpuSampleCount::Count2);
  if (samples->create())
    EXPECT_EQ(moreTextures(), 64u * 32u * 4u + 16u * 16u * 4u * 2u);
  samples.reset();

  texture->destroy();
  EXPECT_EQ(moreTextures(), 0u);
}

TEST_F(PhGpuMemoryTest, ABufferCountsUntilItGoes) {
  {
    auto buffer = device->newBuffer();
    buffer->setType(PhGpuBufferType::Storage);
    buffer->setSize(4096);
    ASSERT_TRUE(buffer->create());
    EXPECT_FALSE(buffer->create()) << "made twice";
    EXPECT_EQ(moreBuffers(), 4096u);
  }
  EXPECT_EQ(moreBuffers(), 0u);
}
