#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhShape2d.hpp>
#include <render/PhShapeRenderer2d.hpp>
#include <render/PhSpriteBatch2d.hpp>
#include <render/PhSpriteMaterial2d.hpp>
#include <render/PhTexturePool.hpp>
#include <resource/texture/PhImageTextureResource.hpp>

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Sprites of a batch come to the same picture, to the bit, as each drawn by the
// shape renderer.
namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 200;
using Sprite = PhSpriteBatch2d::Sprite;

std::shared_ptr<PhImageTextureResource>
picture(int width, int height, float blue,
        PhPixelFormat format = PhPixelFormat::RGBA8) {
  auto image = std::make_shared<PhImage>(width, height, format);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      image->setPixel(x, y,
                      PhColor(static_cast<float>(x) / width,
                              static_cast<float>(y) / height, blue,
                              (x / 4 + y / 4) % 3 == 0 ? 0.4f : 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

class PhSpriteBatch2dRender : public ::testing::Test {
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
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!gpu || !gpu->device())
      GTEST_SKIP() << "no GPU";
    device = gpu->device();
    pictures = {picture(64, 48, 0.2f), picture(33, 70, 0.9f)};
  }

  // Turned, squeezed, mirrored and cut out of two textures, over one another.
  std::vector<Sprite> sprites(int count) const {
    std::vector<Sprite> made;
    for (int i = 0; i < count; ++i) {
      const float t = static_cast<float>(i) * 2.4f;
      Sprite &sprite = made.emplace_back();
      const float w = 0.2f + 0.05f * static_cast<float>(i % 4);
      const float h = 0.3f - 0.03f * static_cast<float>(i % 5);
      sprite.mvp(0, 0) = w * std::cos(t);
      sprite.mvp(1, 0) = w * std::sin(t);
      sprite.mvp(0, 1) = -h * std::sin(t);
      sprite.mvp(1, 1) = h * std::cos(t);
      sprite.mvp(2, 2) = 0.0f;
      sprite.mvp(0, 3) = 0.8f * std::cos(t * 1.7f);
      sprite.mvp(1, 3) = 0.7f * std::sin(t * 1.1f);
      const auto &texture = *pictures[i % 7 < 4 ? 0 : 1];
      sprite.texture = texture.gpuTexture();
      sprite.sampler = pictures[i % 7 < 4 ? 0 : 1]->gpuSampler();
      sprite.flipHorizontal = i % 3 == 0;
      sprite.flipVertical = i % 4 == 0;
      if (i % 2)
        sprite.source = PhRectf(0.25f, 0.125f, 0.5f, 0.3f);
      sprite.tint = PhColor(1.0f, 0.5f + 0.1f * static_cast<float>(i % 5), 0.8f,
                            i % 6 ? 1.0f : 0.5f);
    }
    return made;
  }

  using Draw = std::function<void(PhGpuCommandBuffer &)>;
  // Into the first of `into`, by way of the second where it has several
  // samples.
  static void pass(PhGpuCommandBuffer &commands,
                   const PhTexturePool::Taken (&into)[2], const Draw &draw) {
    PhGpuColorTargetInfo color;
    color.texture = into[1] ? into[1].get() : into[0].get();
    color.resolveTexture = into[1] ? into[0].get() : nullptr;
    color.clear = true;
    color.clearColor = into[0]->clearColor();
    ASSERT_TRUE(commands.beginRenderPass(&color, 1, nullptr));
    commands.setViewport({0.0f, 0.0f, kWidth, kHeight});
    commands.setScissor({0, 0, kWidth, kHeight});
    draw(commands);
    commands.endRenderPass();
  }
  std::vector<uint8_t> bytesOf(PhGpuTexture &texture) {
    const size_t texel =
        texture.format() == PhGpuTextureFormat::RGBA16F ? 8 : 4;
    std::vector<uint8_t> bytes(texel * kWidth * kHeight);
    auto commands = device->acquireCommandBuffer();
    if (!commands || !texture.download(*commands, bytes.data()))
      bytes.clear();
    return bytes;
  }
  std::vector<uint8_t> drawn(PhGpuTextureFormat format,
                             PhGpuSampleCount samples, const Draw &draw) {
    const PhTexturePool::Taken into[2] = {
        PhTexturePool::take(kWidth, kHeight, format),
        samples == PhGpuSampleCount::Count1
            ? nullptr
            : PhTexturePool::take(kWidth, kHeight, format, samples)};
    auto commands = device->acquireCommandBuffer();
    if (!into[0] || !commands)
      return {};
    pass(*commands, into, draw);
    EXPECT_TRUE(commands->submit());
    return bytesOf(*into[0]);
  }

  // Each by itself.
  std::vector<uint8_t> drawnApart(const std::vector<Sprite> &sprites,
                                  PhGpuTextureFormat format,
                                  PhGpuSampleCount samples) {
    const PhShape2d shape = PhShape2d::rect();
    const PhSpriteMaterial2d material;
    std::vector<std::unique_ptr<PhShapeRenderer2d>> renderers;
    return drawn(format, samples, [&](PhGpuCommandBuffer &commands) {
      for (const Sprite &sprite : sprites) {
        PhShapeDraw2d draw;
        draw.shape = &shape;
        draw.material = &material;
        draw.mvp = sprite.mvp;
        draw.texture = sprite.texture;
        draw.sampler = sprite.sampler;
        draw.flipHorizontal = sprite.flipHorizontal;
        draw.flipVertical = sprite.flipVertical;
        draw.source = sprite.source;
        draw.tint = sprite.tint;
        draw.colorFormat = format;
        draw.sampleCount = samples;
        renderers.push_back(std::make_unique<PhShapeRenderer2d>());
        EXPECT_TRUE(renderers.back()->draw(commands, draw));
      }
    });
  }

  PhGpuDevice *device = nullptr;
  std::vector<std::shared_ptr<PhImageTextureResource>> pictures;
};

bool PhSpriteBatch2dRender::_engineReady = false;

} // namespace

TEST_F(PhSpriteBatch2dRender, DrawsWhatEachWouldByItself) {
  const std::vector<Sprite> made = sprites(60);
  for (const auto format :
       {PhGpuTextureFormat::RGBA8, PhGpuTextureFormat::RGBA16F})
    for (const auto samples :
         {PhGpuSampleCount::Count1, PhGpuSampleCount::Count4}) {
      const auto expected = drawnApart(made, format, samples);
      PhSpriteBatch2d batch;
      for (const Sprite &sprite : made)
        batch.add(sprite);
      ASSERT_EQ(batch.size(), made.size());
      ASSERT_TRUE(batch.upload());
      ASSERT_FALSE(expected.empty());
      const auto each =
          drawn(format, samples, [&](PhGpuCommandBuffer &commands) {
            for (size_t i = 0; i < batch.size(); ++i)
              EXPECT_TRUE(batch.draw(commands, i, i + 1, format, samples));
          });
      SCOPED_TRACE(std::to_string(static_cast<int>(format)) + ", " +
                   std::to_string(static_cast<int>(samples)));
      EXPECT_TRUE(each == expected);
      const auto all =
          drawn(format, samples, [&](PhGpuCommandBuffer &commands) {
            EXPECT_TRUE(batch.draw(commands, 0, batch.size(), format, samples));
          });
      if (samples == PhGpuSampleCount::Count1) {
        EXPECT_TRUE(all == expected);
        continue;
      }
      // With several samples a GPU may put together what one draw has over
      // itself, which comes out a little different at a few edges.
      ASSERT_EQ(all.size(), expected.size());
      size_t off = 0;
      for (size_t i = 0; i < all.size(); ++i)
        off += all[i] != expected[i];
      EXPECT_LT(off, all.size() / 1000);
    }
}

// A picture of light too, which an SDR target gets dithered.
TEST_F(PhSpriteBatch2dRender, DrawsLightAsEachWouldByItself) {
  pictures[1] = picture(33, 70, 0.9f, PhPixelFormat::RGBA16F);
  ASSERT_EQ(pictures[1]->gpuTexture()->format(), PhGpuTextureFormat::RGBA16F);
  const std::vector<Sprite> made = sprites(60);
  constexpr auto kOne = PhGpuSampleCount::Count1;
  PhSpriteBatch2d batch;
  for (const Sprite &sprite : made)
    batch.add(sprite);
  ASSERT_TRUE(batch.upload());
  for (const auto format :
       {PhGpuTextureFormat::RGBA8, PhGpuTextureFormat::RGBA16F}) {
    const auto expected = drawnApart(made, format, kOne);
    ASSERT_FALSE(expected.empty());
    EXPECT_TRUE(drawn(format, kOne, [&](PhGpuCommandBuffer &commands) {
                  EXPECT_TRUE(
                      batch.draw(commands, 0, batch.size(), format, kOne));
                }) == expected);
  }
}

TEST_F(PhSpriteBatch2dRender, DrawsAPartOfThem) {
  const std::vector<Sprite> all = sprites(20);
  constexpr auto kFormat = PhGpuTextureFormat::RGBA8;
  constexpr auto kOne = PhGpuSampleCount::Count1;
  PhSpriteBatch2d batch;
  for (const Sprite &sprite : all)
    batch.add(sprite);
  batch.add({}); // of nothing
  EXPECT_EQ(batch.size(), all.size());
  ASSERT_TRUE(batch.upload());
  const auto is = drawn(kFormat, kOne, [&](PhGpuCommandBuffer &commands) {
    EXPECT_TRUE(batch.draw(commands, 5, 13, kFormat, kOne));
    EXPECT_TRUE(batch.draw(commands, 13, 13, kFormat, kOne));
  });
  EXPECT_TRUE(is ==
              drawnApart({all.begin() + 5, all.begin() + 13}, kFormat, kOne));
}

// As a scene with several cameras does: the first picture keeps what it had
// though the batch holds something else by the time any of it is drawn.
TEST_F(PhSpriteBatch2dRender, IsFilledAgainForTheNextPassOfTheSameCommands) {
  const std::vector<Sprite> all = sprites(20);
  const std::vector<Sprite> parts[2] = {{all.begin(), all.begin() + 9},
                                        {all.begin() + 9, all.end()}};
  constexpr auto kFormat = PhGpuTextureFormat::RGBA8;
  constexpr auto kOne = PhGpuSampleCount::Count1;
  PhSpriteBatch2d batch;
  PhTexturePool::Taken into[2][2];
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(commands);
  for (int i = 0; i < 2; ++i) {
    into[i][0] = PhTexturePool::take(kWidth, kHeight, kFormat);
    ASSERT_TRUE(into[i][0]);
    batch.clear();
    for (const Sprite &sprite : parts[i])
      batch.add(sprite);
    pass(*commands, into[i], [&](PhGpuCommandBuffer &commands) {
      EXPECT_TRUE(batch.upload());
      EXPECT_TRUE(batch.draw(commands, 0, batch.size(), kFormat, kOne));
    });
  }
  ASSERT_TRUE(commands->submit());
  for (int i = 0; i < 2; ++i)
    EXPECT_TRUE(bytesOf(*into[i][0]) == drawnApart(parts[i], kFormat, kOne))
        << i;
}
