#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhBloom.hpp>
#include <render/PhPictureMix.hpp>
#include <render/PhTexturePool.hpp>
#include "PhTexturePoolTesting.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A blur and a glow of a small thing on a large picture are only worked out
// where there may be anything of them. They come to the same, to the bit, as
// all over the picture; and what they say of where that is holds.
namespace {

using Box = PhPictureMix::Box;
// Draws what comes of the first texture into the second, with a box only where
// that says.
using Work = std::function<bool(PhGpuCommandBuffer &, PhGpuTexture &,
                                PhGpuTexture &, Box *)>;

class PhPictureAreaRender : public ::testing::Test {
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
  }

  std::vector<uint8_t> bytesOf(PhGpuTexture &texture) {
    const size_t texel =
        texture.format() == PhGpuTextureFormat::RGBA16F ? 8 : 4;
    std::vector<uint8_t> bytes(texel * texture.width() * texture.height());
    auto commands = device->acquireCommandBuffer();
    if (!commands || !texture.download(*commands, bytes.data()))
      bytes.clear();
    return bytes;
  }

  // Of a picture that has something in `thing` alone.
  void expectSame(int width, int height, PhGpuTextureFormat format,
                  const Box &thing, const Work &work, Box &area) {
    PhImage image(width, height, PhPixelFormat::RGBA8);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        const bool isIn =
            x >= thing.x0 && x < thing.x1 && y >= thing.y0 && y < thing.y1;
        image.setPixel(x, y,
                       isIn ? PhColor(1.0f, static_cast<float>(x % 5) / 5.0f,
                                      static_cast<float>(y % 7) / 7.0f, 1.0f)
                            : PhColor(0.0f, 0.0f, 0.0f, 0.0f));
      }
    const auto from =
        PhTexturePool::take(width, height, PhGpuTextureFormat::RGBA8);
    const auto source = PhTexturePool::take(width, height, format);
    const auto whole = PhTexturePool::take(width, height, format);
    const auto part = PhTexturePool::take(width, height, format);
    ASSERT_TRUE(from && source && whole && part);
    auto commands = device->acquireCommandBuffer();
    ASSERT_TRUE(commands);
    ASSERT_TRUE(from->uploadFromImage(*commands, image));
    commands->blitTexture(*from, *source, 0, 0, width, height,
                          source->clearColor());
    area = thing;
    ASSERT_TRUE(work(*commands, *source, *whole, nullptr));
    ASSERT_TRUE(work(*commands, *source, *part, &area));
    ASSERT_TRUE(commands->submit());

    const auto expected = bytesOf(*whole), is = bytesOf(*part);
    ASSERT_FALSE(expected.empty());
    EXPECT_TRUE(is == expected);
    const size_t texel = expected.size() / (size_t{1} * width * height);
    int outside = 0;
    for (size_t i = 0; i < expected.size(); ++i)
      if (expected[i] != 0) {
        const auto at = static_cast<int>(i / texel);
        const int x = at % width, y = at / width;
        ++shown;
        outside += x < area.x0 || x >= area.x1 || y < area.y0 || y >= area.y1;
      }
    EXPECT_GT(shown, 0) << "some of them, at least";
    EXPECT_EQ(outside, 0) << "it is said to be nothing there";
  }

  PhGpuDevice *device = nullptr;
  int shown = 0; // of all pictures: a point far out of focus is not to be seen
};

bool PhPictureAreaRender::_engineReady = false;

struct Place {
  const char *name;
  int width, height;
  Box thing;
};
// Sizes that do not halve evenly among them.
const Place kPlaces[] = {
    {"middle", 640, 360, {300, 150, 340, 180}},
    {"a pixel", 641, 359, {97, 201, 98, 202}},
    {"corner", 641, 359, {0, 0, 20, 9}},
    {"other corner", 333, 517, {320, 500, 333, 517}},
    {"right edge", 1001, 77, {980, 30, 1001, 50}},
    {"all", 200, 100, {0, 0, 200, 100}},
};
constexpr PhGpuTextureFormat kFormats[] = {PhGpuTextureFormat::RGBA8,
                                           PhGpuTextureFormat::RGBA16F};

} // namespace

TEST_F(PhPictureAreaRender, ABlurIsTheSameWhereverItIsWorkedOut) {
  for (const Place &place : kPlaces)
    for (const PhGpuTextureFormat format : kFormats)
      for (const float sigma :
           {0.01f, 0.7f, 3.0f, 4.1f, 13.0f, 60.0f, 900.0f}) {
        SCOPED_TRACE(std::string(place.name) + ", sigma " +
                     std::to_string(sigma));
        Box area;
        expectSame(
            place.width, place.height, format, place.thing,
            [&](PhGpuCommandBuffer &commands, PhGpuTexture &source,
                PhGpuTexture &target, Box *in) {
              return PhPictureMix::blur(commands, source, target, sigma, in);
            },
            area);
        if (place.thing.width() < 50 && place.width == 640 && sigma < 5.0f) {
          EXPECT_LT(area.width(), 130) << "or there is nothing to gain";
          EXPECT_LT(area.height(), 130);
        }
      }
}

TEST_F(PhPictureAreaRender, AGlowIsTheSameWhereverItIsWorkedOut) {
  PhBloom bloom;
  for (const Place &place : kPlaces)
    for (const PhGpuTextureFormat format : kFormats)
      for (const float threshold : {0.0f, 0.6f}) {
        SCOPED_TRACE(std::string(place.name) + ", threshold " +
                     std::to_string(threshold));
        PhBloomSettings settings;
        settings.threshold = threshold;
        settings.intensity = 1.0f;
        Box area;
        expectSame(
            place.width, place.height, format, place.thing,
            [&](PhGpuCommandBuffer &commands, PhGpuTexture &source,
                PhGpuTexture &target, Box *in) {
              return bloom.apply(commands, source, target, settings, in);
            },
            area);
      }
}

// A glow in full where it comes from, and smooth light from a small picture
// around that, look as one that is worked out in full all over.
TEST_F(PhPictureAreaRender, AGlowInTwoPartsLooksTheSame) {
  constexpr int kWidth = 960, kHeight = 540;
  const PhPictureMix::Size all{kWidth, kHeight};
  struct Case {
    const char *name;
    Box thing;
    float radius, intensity, light;
  };
  const Case cases[] = {
      {"small", {200, 260, 230, 285}, 0.7f, 1.0f, 1.0f},
      {"tiny", {501, 101, 509, 109}, 1.0f, 8.0f, 1.0f},
      {"corner", {0, 0, 80, 50}, 1.0f, 1.0f, 1.0f},
      {"wide", {300, 200, 520, 330}, 0.7f, 0.5f, 1.0f},
      {"far edge", {900, 480, 960, 540}, 0.0f, 2.0f, 1.0f},
      {"brighter than white", {400, 200, 440, 240}, 1.0f, 1.0f, 12.0f},
  };
  for (const Case &each : cases)
    for (const PhGpuTextureFormat format : kFormats) {
      const bool isLight = format == PhGpuTextureFormat::RGBA16F;
      SCOPED_TRACE(std::string(each.name) + (isLight ? ", light" : ", signal"));
      PhImage image(kWidth, kHeight, PhPixelFormat::RGBA8);
      image.fill(0, 0, 0, 0);
      for (int y = each.thing.y0; y < each.thing.y1; ++y)
        for (int x = each.thing.x0; x < each.thing.x1; ++x)
          image.setPixel(x, y, PhColor(1.0f, 0.8f, 0.6f, 1.0f));
      const auto from =
          PhTexturePool::take(kWidth, kHeight, PhGpuTextureFormat::RGBA8);
      const auto source = PhTexturePool::take(kWidth, kHeight, format);
      const auto whole = PhTexturePool::take(kWidth, kHeight, format);
      PhBloomSettings settings;
      settings.threshold = 0.5f;
      settings.radius = each.radius;
      settings.intensity = each.intensity * each.light;
      settings.tint = PhColor(0.9f, 1.0f, 0.7f, 1.0f);
      auto commands = device->acquireCommandBuffer();
      ASSERT_TRUE(from && source && whole && commands);
      ASSERT_TRUE(from->uploadFromImage(*commands, image));
      commands->blitTexture(*from, *source, 0, 0, kWidth, kHeight,
                            source->clearColor());
      PhBloom bloom;
      Box area = each.thing;
      ASSERT_TRUE(bloom.apply(*commands, *source, *whole, settings, &area));

      PhBloom::Glow glow{.area = each.thing,
                         .fine = PhBloom::nearOf(each.thing, all)};
      ASSERT_FALSE(glow.fine.empty());
      // With room around, that starts where it likes.
      const PhPictureMix::Corner at{std::max(glow.fine.x0 - 3, 0),
                                    std::max(glow.fine.y0 - 5, 0)};
      const auto part = PhTexturePool::take(glow.fine.x1 - at.x + 2,
                                            glow.fine.y1 - at.y + 1, format);
      ASSERT_TRUE(part);
      ASSERT_TRUE(bloom.applyNear(*commands, {source.get(), {}},
                                  {part.get(), at}, all, settings, glow));
      ASSERT_TRUE(glow.wide);
      EXPECT_LT(glow.wide->width(), 200u);

      // Both over the same.
      const auto over = [&](bool inParts) {
        const auto target = PhTexturePool::take(kWidth, kHeight, format);
        PhGpuColorTargetInfo color;
        color.texture = target.get();
        color.clearColor = PhColor(0.02f, 0.05f, 0.1f, 1.0f);
        EXPECT_TRUE(commands->beginRenderPass(&color, 1));
        PhPictureMix::Mix mix;
        mix.opacity = 0.9f;
        const auto draw = [&](const Box &seen) {
          commands->setScissor({seen.x0, seen.y0, seen.width(), seen.height()});
          EXPECT_TRUE(PhPictureMix::draw(*commands, mix, format,
                                         PhGpuSampleCount::Count1));
        };
        if (inParts) {
          mix.picture = part.get();
          mix.pictureAt = at;
          draw(glow.fine);
          mix.picture = glow.wide.get();
          mix.lit = all;
          mix.without = glow.fine;
          draw(glow.area);
        } else {
          mix.picture = whole.get();
          draw({0, 0, kWidth, kHeight});
        }
        commands->endRenderPass();
        return target;
      };
      const auto expected = over(false), is = over(true);
      ASSERT_TRUE(commands->submit());
      const auto expectedBytes = bytesOf(*expected), isBytes = bytesOf(*is);
      ASSERT_FALSE(expectedBytes.empty());
      double most = 0.0, sum = 0.0;
      int mostAt = 0, lit = 0;
      const size_t count = expectedBytes.size() / (isLight ? 2 : 1);
      for (size_t i = 0; i < count; ++i) {
        const auto valueOf = [&](const std::vector<uint8_t> &bytes) {
          if (!isLight)
            return static_cast<double>(bytes[i]);
          const uint16_t half =
              static_cast<uint16_t>(bytes[i * 2] | bytes[i * 2 + 1] << 8);
          const int exponent = half >> 10 & 31;
          const double light =
              exponent ? std::ldexp(1024 + (half & 1023), exponent - 25)
                       : std::ldexp(half & 1023, -24);
          return 255.0 * std::pow(light, 1.0 / 2.2);
        };
        const double off = std::abs(valueOf(isBytes) - valueOf(expectedBytes));
        sum += off;
        lit += i % 4 == 1 && valueOf(expectedBytes) > (isLight ? 72.0 : 14.0);
        if (off > most) {
          most = off;
          mostAt = static_cast<int>(i / 4);
        }
      }
      EXPECT_GT(lit, 200) << "nothing to compare";
      // A signal is spread over the steps of 8 bits, each in its own way.
      EXPECT_LE(most, isLight ? 0.25 : 2.0)
          << "at " << mostAt % kWidth << ", " << mostAt / kWidth;
      EXPECT_LE(sum / static_cast<double>(count), isLight ? 0.01 : 0.3);
    }
}

// Many things that glow in one picture draw on the same textures.
TEST_F(PhPictureAreaRender, GlowsShareWhatTheyDrawOn) {
  ASSERT_TRUE(phWaitForEmptyTexturePool());
  const auto source = PhTexturePool::take(512, 512, PhGpuTextureFormat::RGBA8);
  const auto target = PhTexturePool::take(512, 512, PhGpuTextureFormat::RGBA8);
  auto commands = device->acquireCommandBuffer();
  ASSERT_TRUE(source && target && commands);
  commands->blitTexture(*target, *source, 0, 0, 512, 512, source->clearColor());
  PhBloom first, second;
  ASSERT_TRUE(first.apply(*commands, *source, *target, {}));
  const uint64_t before = PhTexturePool::bytes();
  ASSERT_TRUE(second.apply(*commands, *source, *target, {}));
  EXPECT_EQ(PhTexturePool::bytes(), before);
  EXPECT_TRUE(commands->submit());
}
