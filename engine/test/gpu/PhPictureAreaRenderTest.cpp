#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhBloom.hpp>
#include <render/PhPictureMix.hpp>
#include <render/PhTexturePool.hpp>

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

// Many things that glow in one picture draw on the same textures.
TEST_F(PhPictureAreaRender, GlowsShareWhatTheyDrawOn) {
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
