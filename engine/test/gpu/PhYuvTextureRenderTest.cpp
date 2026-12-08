#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhYuvConversion.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhTextureResource.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include <gtest/gtest.h>

// Decoded video reaches the GPU as NV12 and is turned into RGB there, with the
// matrix and range the stream declares. These encode known colours the way an
// encoder would, then check both the GPU resolve and the CPU conversion bring
// them back -- a wrong matrix shifts saturated colours by tens of steps, which
// is exactly what a BT.601 file decoded as BT.709 looks like.
namespace {

class TestTexture : public PhTextureResource {
public:
  void prepareGpuResources() override {}
  using PhTextureResource::uploadImageToGpu;
};

struct Rgb {
  int r, g, b;
};

// RGB -> Y'CbCr, as an encoder does it.
void encode(const Rgb &rgb, const PhYuvEncoding &encoding, uint8_t &y,
            uint8_t &cb, uint8_t &cr) {
  double kr = 0.2126, kb = 0.0722;
  if (encoding.matrix == PhYuvMatrix::BT601)
    kr = 0.299, kb = 0.114;
  else if (encoding.matrix == PhYuvMatrix::BT2020)
    kr = 0.2627, kb = 0.0593;
  const double r = rgb.r / 255.0, g = rgb.g / 255.0, b = rgb.b / 255.0;
  const double luma = kr * r + (1.0 - kr - kb) * g + kb * b;
  const double pb = (b - luma) / (2.0 * (1.0 - kb));
  const double pr = (r - luma) / (2.0 * (1.0 - kr));
  auto quantize = [](double v) {
    return static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
  };
  if (encoding.fullRange) {
    y = quantize(luma * 255.0);
    cb = quantize(128.0 + pb * 255.0);
    cr = quantize(128.0 + pr * 255.0);
  } else {
    y = quantize(16.0 + luma * 219.0);
    cb = quantize(128.0 + pb * 224.0);
    cr = quantize(128.0 + pr * 224.0);
  }
}

PhImage solidNv12(int width, int height, const Rgb &rgb,
                  const PhYuvEncoding &encoding) {
  PhImage image(width, height, PhPixelFormat::NV12);
  image.setYuvEncoding(encoding);
  uint8_t y = 0, cb = 0, cr = 0;
  encode(rgb, encoding, y, cb, cr);
  const size_t chroma =
      phImagePlaneOffset(width, height, PhPixelFormat::NV12, 1);
  std::fill(image.data(), image.data() + chroma, y);
  for (size_t i = chroma; i + 1 < image.totalBytes(); i += 2) {
    image.data()[i] = cb;
    image.data()[i + 1] = cr;
  }
  return image;
}

// A capture card's frame: Cb Y0 Cr Y1 for each two pixels, the last pair of
// an odd width half used.
PhImage solidUyvy(int width, int height, const Rgb &rgb,
                  const PhYuvEncoding &encoding) {
  PhImage image(width, height, PhPixelFormat::UYVY);
  image.setYuvEncoding(encoding);
  uint8_t y = 0, cb = 0, cr = 0;
  encode(rgb, encoding, y, cb, cr);
  for (size_t i = 0; i + 3 < image.totalBytes(); i += 4) {
    image.data()[i] = cb;
    image.data()[i + 1] = y;
    image.data()[i + 2] = cr;
    image.data()[i + 3] = y;
  }
  return image;
}

// Saturated primaries are where matrices disagree most; the mixed ones catch
// a swapped chroma pair.
const Rgb kColours[] = {{255, 0, 0},    {0, 255, 0},    {0, 0, 255},
                        {200, 100, 50}, {50, 150, 200}, {128, 128, 128}};

const PhYuvEncoding kEncodings[] = {{PhYuvMatrix::BT709, false},
                                    {PhYuvMatrix::BT601, false},
                                    {PhYuvMatrix::BT709, true},
                                    {PhYuvMatrix::BT2020, false}};

class PhYuvTextureRender : public ::testing::Test {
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
    auto *server = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    if (!server || !server->getDevice())
      GTEST_SKIP() << "no GPU device";
    _device = server->getDevice();
  }

  std::vector<uint8_t> resolveOnGpu(const PhImage &image) {
    TestTexture texture;
    if (!texture.uploadImageToGpu(image) || !texture.getGpuTexture())
      return {};
    EXPECT_EQ(texture.getGpuTexture()->format(), PhGpuTextureFormat::RGBA8);
    std::vector<uint8_t> pixels(
        static_cast<size_t>(image.width()) * image.height() * 4, 0);
    auto commandBuffer = _device->acquireCommandBuffer();
    if (!commandBuffer ||
        !texture.getGpuTexture()->download(*commandBuffer, pixels.data()))
      return {};
    return pixels;
  }

  PhGpuDevice *_device = nullptr;
};

bool PhYuvTextureRender::_engineReady = false;

} // namespace

TEST(PhYuvImage, Nv12PlanesAreLumaThenHalfSizeChroma) {
  // Odd sizes round the chroma plane up: the last column/row of luma still
  // has a chroma sample to pair with.
  EXPECT_EQ(phImagePlaneCount(PhPixelFormat::NV12), 2);
  EXPECT_EQ(phImagePlaneWidth(5, PhPixelFormat::NV12, 1), 3);
  EXPECT_EQ(phImagePlaneHeight(3, PhPixelFormat::NV12, 1), 2);
  EXPECT_EQ(phImagePlaneOffset(5, 3, PhPixelFormat::NV12, 1), 15u);
  EXPECT_EQ(phImageByteSize(5, 3, PhPixelFormat::NV12), 15u + 3 * 2 * 2);
  EXPECT_EQ(phImageByteSize(4, 4, PhPixelFormat::NV12), 16u + 8u);
}

TEST(PhYuvImage, CpuConversionRecoversTheEncodedColours) {
  for (const PhYuvEncoding &encoding : kEncodings) {
    for (const Rgb &rgb : kColours) {
      const PhImage image = solidNv12(8, 8, rgb, encoding);
      PhImage rgba;
      ASSERT_TRUE(phConvertYuvImage(image, rgba));
      ASSERT_EQ(rgba.format(), PhPixelFormat::RGBA8);
      const uint8_t *p = rgba.data() + (4 * 8 + 4) * 4;
      EXPECT_NEAR(p[0], rgb.r, 3) << "matrix " << int(encoding.matrix);
      EXPECT_NEAR(p[1], rgb.g, 3) << "matrix " << int(encoding.matrix);
      EXPECT_NEAR(p[2], rgb.b, 3) << "matrix " << int(encoding.matrix);
      EXPECT_EQ(p[3], 255);
    }
  }
}

TEST(PhYuvImage, ConvertExpandsYuvForPixelReaders) {
  const PhImage image =
      solidNv12(6, 4, {200, 100, 50}, {PhYuvMatrix::BT709, false});
  ASSERT_TRUE(PhImageOps::needsExpansion(image.format()));
  auto rgba = PhImageOps::convert(image, PhPixelFormat::RGBA8);
  ASSERT_TRUE(rgba);
  EXPECT_EQ(rgba->format(), PhPixelFormat::RGBA8);
  EXPECT_NEAR(rgba->data()[0], 200, 3);
}

TEST_F(PhYuvTextureRender, GpuResolveRecoversTheEncodedColours) {
  for (const PhYuvEncoding &encoding : kEncodings) {
    for (const Rgb &rgb : kColours) {
      const std::vector<uint8_t> pixels =
          resolveOnGpu(solidNv12(16, 16, rgb, encoding));
      ASSERT_FALSE(pixels.empty());
      const uint8_t *p = pixels.data() + (8 * 16 + 8) * 4;
      EXPECT_NEAR(p[0], rgb.r, 2) << "matrix " << int(encoding.matrix)
                                  << " full " << encoding.fullRange;
      EXPECT_NEAR(p[1], rgb.g, 2) << "matrix " << int(encoding.matrix)
                                  << " full " << encoding.fullRange;
      EXPECT_NEAR(p[2], rgb.b, 2) << "matrix " << int(encoding.matrix)
                                  << " full " << encoding.fullRange;
      EXPECT_EQ(p[3], 255);
    }
  }
}

TEST_F(PhYuvTextureRender, ResolvesOddSizedFrames) {
  // The chroma texture is (w+1)/2 x (h+1)/2; a size mismatch between it and
  // the plane would fail the upload rather than show a wrong picture.
  const PhImage image =
      solidNv12(15, 9, {50, 150, 200}, {PhYuvMatrix::BT709, false});
  const std::vector<uint8_t> pixels = resolveOnGpu(image);
  ASSERT_FALSE(pixels.empty());
  const uint8_t *last = pixels.data() + (15 * 9 - 1) * 4;
  EXPECT_NEAR(last[0], 50, 2);
  EXPECT_NEAR(last[1], 150, 2);
  EXPECT_NEAR(last[2], 200, 2);
}

TEST_F(PhYuvTextureRender, ReuploadsWhenTheEncodingChanges) {
  // The same texture fed a BT.601 frame after a BT.709 one -- a playlist, or
  // a stream whose type changes -- has to pick up the new matrix.
  TestTexture texture;
  const Rgb red{255, 0, 0};
  ASSERT_TRUE(texture.uploadImageToGpu(
      solidNv12(16, 16, red, {PhYuvMatrix::BT709, false})));
  ASSERT_TRUE(texture.uploadImageToGpu(
      solidNv12(16, 16, red, {PhYuvMatrix::BT601, false})));
  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.getGpuTexture()->download(*commandBuffer, pixels.data()));
  EXPECT_NEAR(pixels[0], 255, 2);
  EXPECT_NEAR(pixels[1], 0, 2);
  EXPECT_NEAR(pixels[2], 0, 2);
}

TEST(PhYuvImage, UyvyIsOnePlaneOfPairs) {
  // Four bytes a pair, an odd width's last pair half used; uploaded as one
  // RGBA8 texel a pair.
  EXPECT_TRUE(phIsYuvFormat(PhPixelFormat::UYVY));
  EXPECT_TRUE(PhImageOps::needsExpansion(PhPixelFormat::UYVY));
  EXPECT_EQ(phImagePlaneCount(PhPixelFormat::UYVY), 1);
  EXPECT_EQ(phImagePlaneFormat(PhPixelFormat::UYVY, 0), PhPixelFormat::RGBA8);
  EXPECT_EQ(phImagePlaneWidth(5, PhPixelFormat::UYVY, 0), 3);
  EXPECT_EQ(phImagePlaneHeight(3, PhPixelFormat::UYVY, 0), 3);
  EXPECT_EQ(phImageRowBytes(5, PhPixelFormat::UYVY), 12u);
  EXPECT_EQ(phImageRowBytes(6, PhPixelFormat::UYVY), 12u);
  EXPECT_EQ(phImageByteSize(5, 3, PhPixelFormat::UYVY), 36u);
  EXPECT_EQ(PhImage(1920, 1080, PhPixelFormat::UYVY).totalBytes(),
            1920u * 1080 * 2);
}

TEST(PhYuvImage, CpuConversionOfUyvyGivesRgba) {
  // The card kernel writes BGRA; a pixel reader is promised RGBA.
  for (const PhYuvEncoding &encoding : kEncodings) {
    for (const Rgb &rgb : kColours) {
      const PhImage image = solidUyvy(7, 4, rgb, encoding);
      auto rgba = PhImageOps::convert(image, PhPixelFormat::RGBA8);
      ASSERT_TRUE(rgba);
      ASSERT_EQ(rgba->format(), PhPixelFormat::RGBA8);
      for (const int x : {0, 3, 6}) {
        const uint8_t *p = rgba->data() + (2 * 7 + x) * 4;
        EXPECT_NEAR(p[0], rgb.r, 3) << "matrix " << int(encoding.matrix);
        EXPECT_NEAR(p[1], rgb.g, 3) << "matrix " << int(encoding.matrix);
        EXPECT_NEAR(p[2], rgb.b, 3) << "matrix " << int(encoding.matrix);
        EXPECT_EQ(p[3], 255);
      }
    }
  }
}

TEST_F(PhYuvTextureRender, GpuResolvesUyvy) {
  for (const PhYuvEncoding &encoding : kEncodings) {
    for (const Rgb &rgb : kColours) {
      const std::vector<uint8_t> pixels =
          resolveOnGpu(solidUyvy(16, 16, rgb, encoding));
      ASSERT_FALSE(pixels.empty());
      for (const int x : {8, 9}) {
        const uint8_t *p = pixels.data() + (8 * 16 + x) * 4;
        EXPECT_NEAR(p[0], rgb.r, 2) << "matrix " << int(encoding.matrix)
                                    << " full " << encoding.fullRange;
        EXPECT_NEAR(p[1], rgb.g, 2) << "matrix " << int(encoding.matrix)
                                    << " full " << encoding.fullRange;
        EXPECT_NEAR(p[2], rgb.b, 2) << "matrix " << int(encoding.matrix)
                                    << " full " << encoding.fullRange;
        EXPECT_EQ(p[3], 255);
      }
    }
  }
}

TEST_F(PhYuvTextureRender, UyvyPixelsTakeTheirOwnLuma) {
  // Grey, a different luma at every pixel of an odd width: each pixel has to
  // read its own half of the pair, and the last its pair's first.
  constexpr int kWidth = 13, kHeight = 3;
  PhImage image(kWidth, kHeight, PhPixelFormat::UYVY);
  image.setYuvEncoding({PhYuvMatrix::BT709, false});
  const size_t stride = phImageRowBytes(kWidth, PhPixelFormat::UYVY);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < (kWidth + 1) / 2 * 2; ++x) {
      uint8_t *pair = image.data() + y * stride + x / 2 * 4;
      pair[0] = pair[2] = 128;
      pair[x % 2 ? 3 : 1] = static_cast<uint8_t>(20 + 15 * x + y);
    }
  const std::vector<uint8_t> pixels = resolveOnGpu(image);
  ASSERT_FALSE(pixels.empty());
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const int grey = static_cast<int>(
          std::lround((20 + 15 * x + y - 16) * 255.0 / 219.0));
      const uint8_t *p = pixels.data() + (y * kWidth + x) * 4;
      EXPECT_NEAR(p[0], grey, 1) << x << "," << y;
      EXPECT_NEAR(p[1], grey, 1) << x << "," << y;
      EXPECT_NEAR(p[2], grey, 1) << x << "," << y;
    }
}

TEST_F(PhYuvTextureRender, UyvySecondPixelsAverageTheirNeighboursChroma) {
  // Chroma is sited with a pair's first pixel. The second lies halfway to the
  // next pair's and takes the average of the two; the last pair has no next,
  // so its second pixel keeps the pair's own.
  const PhYuvEncoding bt709{PhYuvMatrix::BT709, false};
  PhImage image = solidUyvy(6, 2, {255, 0, 0}, bt709);
  const PhImage blue = solidUyvy(6, 2, {0, 0, 255}, bt709);
  const size_t stride = phImageRowBytes(6, PhPixelFormat::UYVY);
  for (int y = 0; y < 2; ++y) // pairs 1 and 2 blue, pair 0 red
    std::copy(blue.data() + y * stride + 4, blue.data() + y * stride + 12,
              image.data() + y * stride + 4);
  const std::vector<uint8_t> pixels = resolveOnGpu(image);
  ASSERT_FALSE(pixels.empty());

  // Pixel 1's expectation: red's luma, and the average of red's and blue's
  // chroma, as the CPU conversion decodes it.
  PhImage between = solidUyvy(2, 1, {255, 0, 0}, bt709);
  between.data()[0] = static_cast<uint8_t>(
      (image.data()[0] + image.data()[4] + 1) / 2);
  between.data()[2] = static_cast<uint8_t>(
      (image.data()[2] + image.data()[6] + 1) / 2);
  PhImage expected;
  ASSERT_TRUE(phConvertYuvImage(between, expected));
  for (int c = 0; c < 3; ++c)
    EXPECT_NEAR(pixels[4 + c], expected.data()[c], 2) << "channel " << c;

  EXPECT_NEAR(pixels[0], 255, 2); // pixel 0: red
  EXPECT_NEAR(pixels[2], 0, 2);
  EXPECT_NEAR(pixels[5 * 4 + 0], 0, 2); // pixel 5, the last: blue
  EXPECT_NEAR(pixels[5 * 4 + 2], 255, 2);
}

TEST_F(PhYuvTextureRender, SwitchesBetweenNv12AndUyvy) {
  // A texture fed a file's NV12 and then a card's UYVY (its source changed)
  // rebuilds its staging textures for the other layout.
  TestTexture texture;
  const PhYuvEncoding bt709{PhYuvMatrix::BT709, false};
  ASSERT_TRUE(
      texture.uploadImageToGpu(solidNv12(16, 16, {255, 0, 0}, bt709)));
  ASSERT_TRUE(
      texture.uploadImageToGpu(solidUyvy(16, 16, {0, 255, 0}, bt709)));
  ASSERT_TRUE(
      texture.uploadImageToGpu(solidNv12(16, 16, {0, 0, 255}, bt709)));
  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.getGpuTexture()->download(*commandBuffer, pixels.data()));
  EXPECT_NEAR(pixels[0], 0, 2);
  EXPECT_NEAR(pixels[1], 0, 2);
  EXPECT_NEAR(pixels[2], 255, 2);
}
