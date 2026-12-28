// The mipmaps of a picture that is an asset of its own: averaged as what it is
// used as (PhMeta::PictureUse), or said to be.

#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhLease.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuSampler.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhColorConvertBlit.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhShaderMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>

#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

namespace {

constexpr int kSide = 128;
constexpr int kSmall = 8;

// What the green of green dots is from afar, with black that nobody is to see
// between them.
constexpr int kAsColor = 200;
constexpr int kAsNumbers = 100;

class PhPictureMipmaps : public ::testing::Test {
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
    PhImage dots(kSide, kSide, PhPixelFormat::RGBA8);
    for (int i = 0; i < kSide * kSide; ++i) {
      const bool isDot = (i % kSide + i / kSide) % 2 == 0;
      const uint8_t pixel[] = {0, uint8_t(isDot ? 200 : 0), 0,
                               uint8_t(isDot ? 255 : 0)};
      std::memcpy(dots.data() + i * 4, pixel, 4);
    }
    const std::string path = PhFilePath::toUtf8(phTestFile("dots.png"));
    ASSERT_TRUE(PhWriteImage(path, dots));
    texture = std::dynamic_pointer_cast<PhImageTextureResource>(
        resources().createInternal("dots", [&] {
          auto made = std::make_shared<PhImageTextureResource>();
          made->setSourcePath(path);
          made->setMipmaps(true);
          return made;
        }));
    ASSERT_TRUE(texture);
  }
  void TearDown() override {
    texture.reset();
    if (_engineReady)
      resources().destroyAll();
  }

  static PhResourceServer &resources() {
    return PhEngine::instance().getSubsystem<PhResourceServer>();
  }

  // The green of the texture drawn at the size of a level of it.
  int greenFromAfar() {
    EXPECT_TRUE(resources().waitForLoads(std::chrono::seconds(30)));
    if (!texture->gpuTexture())
      return -1;
    EXPECT_EQ(texture->gpuTexture()->mipLevels(), 8u);
    auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
    auto target = device->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA8);
    target->setSize(kSmall, kSmall);
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    if (!target->create())
      return -1;
    const auto sampler = PhColorConvertBlit::newSampler();
    auto commands = device->acquireCommandBuffer();
    std::vector<uint8_t> pixels(kSmall * kSmall * 4);
    if (!PhColorConvertBlit::draw(*commands, *texture->gpuTexture(), *sampler,
                                  *target) ||
        !target->download(*commands, pixels.data()))
      return -1;
    EXPECT_NEAR(pixels[3], 128, 2) << "half of it is seen through";
    return pixels[1];
  }

  std::shared_ptr<PhImageTextureResource> texture;
};

bool PhPictureMipmaps::_engineReady = false;

} // namespace

TEST_F(PhPictureMipmaps, AColorIsWithoutWhatNobodySees) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColorMap(texture);
  const PhLease<PhUnlitMaterial3dResource> use(material);
  EXPECT_NEAR(greenFromAfar(), kAsColor, 2);
  EXPECT_TRUE(texture->image()->mipmaps().empty())
      << "kept where they are needed only";

  // Turned on while it is drawn.
  texture->setMipmaps(false);
  ASSERT_TRUE(resources().waitForLoads(std::chrono::seconds(30)));
  EXPECT_EQ(texture->gpuTexture()->mipLevels(), 1u);
  texture->setMipmaps(true);
  EXPECT_NEAR(greenFromAfar(), kAsColor, 2);
}

TEST_F(PhPictureMipmaps, WhoeverDrawsItWithoutSayingAsWhatHasAColor) {
  const PhLease<PhImageTextureResource> use(texture);
  EXPECT_NEAR(greenFromAfar(), kAsColor, 2);
}

TEST_F(PhPictureMipmaps, NumbersAreAveragedAsNumbers) {
  auto surface = std::make_shared<PhPbrMaterial3dResource>();
  surface->setMetalnessRoughnessMap(texture);
  {
    const PhLease<PhPbrMaterial3dResource> use(surface);
    EXPECT_NEAR(greenFromAfar(), kAsNumbers, 2);
  }
  // What it was used as is over with the use.
  surface->setMetalnessRoughnessMap(nullptr);
  surface->setBaseColorMap(texture);
  const PhLease<PhPbrMaterial3dResource> use(surface);
  EXPECT_NEAR(greenFromAfar(), kAsColor, 2);
  // And as something else as well, while it is drawn.
  surface->setNormalMap(texture);
  EXPECT_NEAR(greenFromAfar(), kAsNumbers, 2);
}

TEST_F(PhPictureMipmaps, WhatItIsSaidToBeCounts) {
  auto material = std::make_shared<PhShaderMaterial3dResource>();
  material->setTextures({{"any", texture}});
  const PhLease<PhShaderMaterial3dResource> use(material);
  EXPECT_NEAR(greenFromAfar(), kAsNumbers, 2) << "only a person knows";
  texture->setCompression(PhTextureCompression::Color);
  EXPECT_NEAR(greenFromAfar(), kAsColor, 2);
  texture->setCompression(PhTextureCompression::Data);
  EXPECT_NEAR(greenFromAfar(), kAsNumbers, 2);
}
