#include <PhEngine.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhLightCurve.hpp>
#include <core/PhYuvConversion.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuSampler.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <media/PhMediaPlayer.hpp>
#include <media/PhVideoReading.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhYuvResolver.hpp>
#include <resource/texture/PhTextureResource.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <thread>
#include <vector>

#include "../PhTestMovies.hpp"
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

// Ten-bit frames of one colour, the 8-bit encoding times four (what video
// range is in ten bits).
PhImage solidP010(int width, int height, const Rgb &rgb,
                  const PhYuvEncoding &encoding) {
  PhImage image(width, height, PhPixelFormat::P010);
  image.setYuvEncoding(encoding);
  uint8_t y = 0, cb = 0, cr = 0;
  encode(rgb, encoding, y, cb, cr);
  auto *samples = reinterpret_cast<uint16_t *>(image.data());
  const size_t lumaCount = static_cast<size_t>(width) * height;
  const size_t total = image.totalBytes() / 2;
  for (size_t i = 0; i < lumaCount; ++i)
    samples[i] = static_cast<uint16_t>(y * 4 << 6);
  for (size_t i = lumaCount; i + 1 < total; i += 2) {
    samples[i] = static_cast<uint16_t>(cb * 4 << 6);
    samples[i + 1] = static_cast<uint16_t>(cr * 4 << 6);
  }
  return image;
}

// Sets sample `index` (0-11, UYVY's order) of a v210 group.
void setV210Sample(uint8_t *group, int index, int value) {
  uint32_t word;
  std::memcpy(&word, group + index / 3 * 4, 4);
  const int shift = 10 * (index % 3);
  word = (word & ~(0x3ffu << shift)) | (static_cast<uint32_t>(value) << shift);
  std::memcpy(group + index / 3 * 4, &word, 4);
}

PhImage solidV210(int width, int height, const Rgb &rgb,
                  const PhYuvEncoding &encoding) {
  PhImage image(width, height, PhPixelFormat::V210);
  image.setYuvEncoding(encoding);
  uint8_t y = 0, cb = 0, cr = 0;
  encode(rgb, encoding, y, cb, cr);
  for (size_t group = 0; group + 15 < image.totalBytes(); group += 16)
    for (int i = 0; i < 12; ++i) // Cb Y Cr Y, repeated
      setV210Sample(image.data() + group, i,
                    (i % 2        ? y
                     : i % 4 == 0 ? cb
                                  : cr) *
                        4);
  return image;
}

float halfToFloat(uint16_t half) {
  const uint32_t sign = (half >> 15) & 1u;
  const int exponent = (half >> 10) & 0x1f;
  const uint32_t mantissa = half & 0x3ffu;
  float value;
  if (exponent == 0)
    value = std::ldexp(static_cast<float>(mantissa), -24);
  else if (exponent == 31)
    value = mantissa ? NAN : INFINITY;
  else
    value = std::ldexp(static_cast<float>(mantissa | 0x400u), exponent - 25);
  return sign ? -value : value;
}

// Signals as an HDR camera might send them, R'G'B' 0-255: dark, around
// reference white, a bright highlight, saturated colours.
const Rgb kHdrSignals[] = {{40, 40, 40},    {148, 148, 148}, {191, 191, 191},
                           {240, 240, 240}, {200, 60, 30},   {30, 120, 210}};

const PhColorSpace kHdrSpaces[] = {
    {PhColorPrimaries::BT2020, PhColorTransfer::Pq},
    {PhColorPrimaries::BT2020, PhColorTransfer::Hlg},
    {PhColorPrimaries::BT2020, PhColorTransfer::Sdr}};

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
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!server || !server->device())
      GTEST_SKIP() << "no GPU device";
    _device = server->device();
  }

  std::unique_ptr<PhGpuTexture> makeTexture(PhGpuTextureFormat format,
                                            int width, int height,
                                            PhGpuTextureUsage usage) {
    auto texture = _device->newTexture();
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(format);
    texture->setSize(width, height);
    texture->setUsage(usage);
    texture->setMipLevels(1);
    return texture->create() ? std::move(texture) : nullptr;
  }

  // An NV12 frame resolved by PhYuvResolver into a target of `format`, read
  // back into `out` (sized for it). Everything stays alive until the download
  // has submitted the work.
  bool resolveNv12Into(const PhImage &image, PhGpuTextureFormat format,
                       void *out) {
    const int w = image.width(), h = image.height();
    auto luma =
        makeTexture(PhGpuTextureFormat::R8, w, h, PhGpuTextureUsage::Sampler);
    auto chroma = makeTexture(PhGpuTextureFormat::RG8, (w + 1) / 2, (h + 1) / 2,
                              PhGpuTextureUsage::Sampler);
    auto target = makeTexture(format, w, h,
                              PhGpuTextureUsage::Sampler |
                                  PhGpuTextureUsage::ColorTarget);
    auto sampler = _device->newSampler();
    if (!luma || !chroma || !target || !sampler->create())
      return false;
    auto commandBuffer = _device->acquireCommandBuffer();
    return commandBuffer &&
           luma->uploadFromImage(*commandBuffer, image, false, 0) &&
           chroma->uploadFromImage(*commandBuffer, image, false, 1) &&
           PhYuvResolver::resolve(*commandBuffer, *luma, *sampler, *chroma,
                                  *sampler, image.yuvEncoding(), *target,
                                  image.colorSpace()) &&
           target->download(*commandBuffer, out);
  }

  // An NV12 frame resolved into linear light (an RGBA16F target), as floats:
  // four a pixel.
  std::vector<float> resolveLinearOnGpu(const PhImage &image) {
    std::vector<uint16_t> halves(static_cast<size_t>(image.width()) *
                                 image.height() * 4);
    if (!resolveNv12Into(image, PhGpuTextureFormat::RGBA16F, halves.data()))
      return {};
    std::vector<float> pixels(halves.size());
    std::transform(halves.begin(), halves.end(), pixels.begin(), halfToFloat);
    return pixels;
  }

  // The same into an RGBA8 target: an SDR picture.
  std::vector<uint8_t> resolveSdrOnGpu(const PhImage &image) {
    std::vector<uint8_t> pixels(
        static_cast<size_t>(image.width()) * image.height() * 4, 0);
    if (!resolveNv12Into(image, PhGpuTextureFormat::RGBA8, pixels.data()))
      return {};
    return pixels;
  }

  std::vector<uint8_t> resolveOnGpu(const PhImage &image) {
    TestTexture texture;
    if (!texture.uploadImageToGpu(image) || !texture.gpuTexture())
      return {};
    EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA8);
    std::vector<uint8_t> pixels(
        static_cast<size_t>(image.width()) * image.height() * 4, 0);
    auto commandBuffer = _device->acquireCommandBuffer();
    if (!commandBuffer ||
        !texture.gpuTexture()->download(*commandBuffer, pixels.data()))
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
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, pixels.data()));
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
      const int grey =
          static_cast<int>(std::lround((20 + 15 * x + y - 16) * 255.0 / 219.0));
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
  between.data()[0] =
      static_cast<uint8_t>((image.data()[0] + image.data()[4] + 1) / 2);
  between.data()[2] =
      static_cast<uint8_t>((image.data()[2] + image.data()[6] + 1) / 2);
  PhImage expected;
  ASSERT_TRUE(phConvertYuvImage(between, expected));
  for (int c = 0; c < 3; ++c)
    EXPECT_NEAR(pixels[4 + c], expected.data()[c], 2) << "channel " << c;

  EXPECT_NEAR(pixels[0], 255, 2); // pixel 0: red
  EXPECT_NEAR(pixels[2], 0, 2);
  EXPECT_NEAR(pixels[5 * 4 + 0], 0, 2); // pixel 5, the last: blue
  EXPECT_NEAR(pixels[5 * 4 + 2], 255, 2);
}

// The signal an NV12 image decodes to, as 0-1 R'G'B': its CPU decode with the
// colour left as SDR BT.709, which passes the signal through untouched.
PhRgbF decodedSignal(int width, int height, const Rgb &signal,
                     const PhYuvEncoding &encoding) {
  PhImage rgba;
  EXPECT_TRUE(
      phConvertYuvImage(solidNv12(width, height, signal, encoding), rgba));
  const uint8_t *p = rgba.data();
  return {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
}

TEST(PhYuvImage, CpuConversionTonesHdrDownForPixelReaders) {
  const PhYuvEncoding bt2020{PhYuvMatrix::BT2020, false};
  for (const PhColorSpace &space : kHdrSpaces)
    for (const Rgb &signal : kHdrSignals) {
      PhImage image = solidNv12(4, 4, signal, bt2020);
      image.setColorSpace(space);
      PhImage rgba;
      ASSERT_TRUE(phConvertYuvImage(image, rgba));
      const PhRgbF light =
          phSignalToLinear(decodedSignal(4, 4, signal, bt2020), space);
      const PhRgbF sdr = space.isHdr() ? phToneMapToSdr(light) : light;
      const PhRgbF expected = phLinearToSignal({std::clamp(sdr.r, 0.0f, 1.0f),
                                                std::clamp(sdr.g, 0.0f, 1.0f),
                                                std::clamp(sdr.b, 0.0f, 1.0f)},
                                               {});
      EXPECT_NEAR(rgba.data()[0], expected.r * 255.0f, 1.0f)
          << "transfer " << int(space.transfer) << " signal " << signal.r;
      EXPECT_NEAR(rgba.data()[1], expected.g * 255.0f, 1.0f);
      EXPECT_NEAR(rgba.data()[2], expected.b * 255.0f, 1.0f);
    }
}

TEST_F(PhYuvTextureRender, GpuTonesHdrDownLikeTheCpu) {
  // An HDR (or wide-gamut) frame into an RGBA8 texture is SDR, the same SDR
  // the CPU conversion gives a pixel reader.
  const PhYuvEncoding bt2020{PhYuvMatrix::BT2020, false};
  for (const PhColorSpace &space : kHdrSpaces)
    for (const Rgb &signal : kHdrSignals) {
      PhImage image = solidNv12(16, 16, signal, bt2020);
      image.setColorSpace(space);
      const std::vector<uint8_t> pixels = resolveSdrOnGpu(image);
      ASSERT_FALSE(pixels.empty());
      PhImage cpu;
      ASSERT_TRUE(phConvertYuvImage(image, cpu));
      const uint8_t *p = pixels.data() + (8 * 16 + 8) * 4;
      for (int c = 0; c < 3; ++c)
        EXPECT_NEAR(p[c], cpu.data()[c], 3)
            << "transfer " << int(space.transfer) << " signal " << signal.r
            << " channel " << c;
      EXPECT_EQ(p[3], 255);
    }
}

TEST_F(PhYuvTextureRender, GpuResolvesHdrToLinearLight) {
  // Into an RGBA16F texture the frame is the engine's linear light, HDR kept:
  // PQ's 58% is reference white (1.0), its highlights well past it.
  const PhYuvEncoding bt2020{PhYuvMatrix::BT2020, false};
  for (const PhColorSpace &space : kHdrSpaces)
    for (const Rgb &signal : kHdrSignals) {
      PhImage image = solidNv12(16, 16, signal, bt2020);
      image.setColorSpace(space);
      const std::vector<float> pixels = resolveLinearOnGpu(image);
      ASSERT_FALSE(pixels.empty());
      const PhRgbF expected =
          phSignalToLinear(decodedSignal(16, 16, signal, bt2020), space);
      const float *p = pixels.data() + (8 * 16 + 8) * 4;
      const float want[3] = {expected.r, expected.g, expected.b};
      for (int c = 0; c < 3; ++c)
        // The CPU's signal is 8-bit; PQ's steps are steep, a few % of light.
        EXPECT_NEAR(p[c], want[c], std::max(0.04f * std::abs(want[c]), 0.005f))
            << "transfer " << int(space.transfer) << " signal " << signal.r
            << " channel " << c;
      EXPECT_FLOAT_EQ(p[3], 1.0f);
    }

  PhImage white =
      solidNv12(16, 16, {148, 148, 148}, {PhYuvMatrix::BT2020, true});
  white.setColorSpace({PhColorPrimaries::BT2020, PhColorTransfer::Pq});
  const std::vector<float> pixels = resolveLinearOnGpu(white);
  ASSERT_FALSE(pixels.empty());
  EXPECT_NEAR(pixels[1], 1.0f, 0.03f); // 148/255 = 0.580, PQ's 203 cd/m2
}

TEST_F(PhYuvTextureRender, ATextureKeepsAnHdrFrameAsLinearLight) {
  // What a texture resource makes of a frame that is not SDR BT.709: the
  // engine's linear light, in a float texture (phHoldsLinearLight), so an HDR
  // scene keeps its highlights and whatever draws it into SDR tones it down
  // there. An SDR BT.709 frame stays the RGBA8 it always was.
  PhImage hdr =
      solidP010(16, 16, {240, 240, 240}, {PhYuvMatrix::BT2020, false});
  hdr.setColorSpace({PhColorPrimaries::BT2020, PhColorTransfer::Pq});
  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(hdr));
  ASSERT_NE(texture.gpuTexture(), nullptr);
  EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA16F);
  EXPECT_TRUE(phHoldsLinearLight(texture.gpuTexture()->format()));

  std::vector<uint16_t> halves(16 * 16 * 4);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, halves.data()));
  const PhRgbF expected = phSignalToLinear(
      decodedSignal(16, 16, {240, 240, 240}, {PhYuvMatrix::BT2020, false}),
      hdr.colorSpace());
  ASSERT_GT(expected.g, 4.0f) << "the test frame is not a highlight";
  const float green = halfToFloat(halves[(8 * 16 + 8) * 4 + 1]);
  EXPECT_NEAR(green, expected.g, expected.g * 0.04f)
      << "the highlight did not survive";

  // Back to SDR, the same texture is rebuilt as RGBA8.
  ASSERT_TRUE(texture.uploadImageToGpu(
      solidP010(16, 16, {128, 128, 128}, {PhYuvMatrix::BT709, false})));
  EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA8);
}

// A camera's log as movies have it: a curve, steep at the top, and a matrix
// from wider primaries.
std::shared_ptr<const PhLightCurve> logCurve() {
  auto curve = std::make_shared<PhLightCurve>();
  for (int i = 0; i < 4096; ++i) {
    const float light = (std::exp2(i / 4095.0f * 14.0f) - 4.0f) / 270.0f;
    curve->entries.push_back({light, light, light});
  }
  curve->toLight = {{{1.66f, -0.59f, -0.07f, 0.0f},
                     {-0.12f, 1.13f, -0.01f, 0.002f},
                     {-0.02f, -0.10f, 1.12f, 0.0f}}};
  return curve;
}

// However a frame comes, its light is what the CPU works out of the same
// signal; and the texture goes back to what it was without a curve.
TEST_F(PhYuvTextureRender, ALightCurveIsAppliedToEveryKindOfFrame) {
  const auto curve = logCurve();
  TestTexture texture;
  const auto expectLight = [&](PhImage image, const std::string &what) {
    // The signal, read before the frame is said to be a log.
    const auto signals = PhImageOps::convert(image, PhPixelFormat::RGBA8);
    ASSERT_TRUE(signals) << what;
    image.setLightCurve(curve);
    ASSERT_TRUE(texture.uploadImageToGpu(image)) << what;
    ASSERT_NE(texture.gpuTexture(), nullptr) << what;
    ASSERT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA16F)
        << what;
    std::vector<uint16_t> halves(16 * 16 * 4);
    auto commandBuffer = _device->acquireCommandBuffer();
    ASSERT_TRUE(commandBuffer);
    ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, halves.data()));
    const size_t at = (8 * 16 + 8) * 4;
    const uint8_t *p = signals->data() + at;
    const auto light = [&](float by) {
      return (*curve)(
          {p[0] / 255.0f + by, p[1] / 255.0f + by, p[2] / 255.0f + by});
    };
    const PhRgbF wanted = light(0.0f);
    // The CPU's signal is in eight bits, and a step of them in a log is a good
    // deal of light: as far as one and a half of them go.
    float step = 0.002f;
    for (const float by : {-1.5f / 255.0f, 1.5f / 255.0f}) {
      const PhRgbF off = light(by);
      step = std::max({step, std::abs(off.r - wanted.r),
                       std::abs(off.g - wanted.g), std::abs(off.b - wanted.b)});
    }
    // And the half floats of the curve and of the texture.
    const float slack = 2.0f * step + 0.0015f * std::max({std::abs(wanted.r),
                                                          std::abs(wanted.g),
                                                          std::abs(wanted.b)});
    EXPECT_NEAR(halfToFloat(halves[at]), wanted.r, slack) << what;
    EXPECT_NEAR(halfToFloat(halves[at + 1]), wanted.g, slack) << what;
    EXPECT_NEAR(halfToFloat(halves[at + 2]), wanted.b, slack) << what;
    EXPECT_NEAR(halfToFloat(halves[at + 3]), p[3] / 255.0f, 1e-3f) << what;
  };
  const auto expectAsBefore = [&](const PhImage &image) {
    ASSERT_TRUE(texture.uploadImageToGpu(image));
    EXPECT_EQ(texture.gpuTexture()->format(), PhGpuTextureFormat::RGBA8);
  };

  for (const PhYuvEncoding &encoding : kEncodings)
    for (const Rgb &rgb : kColours) {
      expectLight(solidNv12(16, 16, rgb, encoding), "NV12");
      expectLight(solidP010(16, 16, rgb, {encoding.matrix, false}), "P010");
      expectLight(solidUyvy(16, 16, rgb, encoding), "UYVY");
      expectLight(solidV210(16, 16, rgb, {encoding.matrix, false}), "v210");
      expectAsBefore(solidNv12(16, 16, rgb, encoding));
    }
  PhImage picture(16, 16, PhPixelFormat::RGBA8);
  picture.fill(200, 90, 30, 128);
  expectAsBefore(picture);
  expectLight(std::move(picture), "RGBA8");
  PhImage plain(16, 16, PhPixelFormat::RGBA8);
  plain.fill(10, 20, 30, 255);
  expectAsBefore(plain);
  const std::vector<uint8_t> untouched = resolveOnGpu(plain);
  ASSERT_FALSE(untouched.empty());
  EXPECT_EQ(untouched[0], 10);

  // A block of one colour: both ends 565 white and red, all texels the second.
  PhImage blocks(16, 16, PhPixelFormat::BC1_RGB);
  for (size_t i = 0; i + 7 < blocks.totalBytes(); i += 8) {
    const uint8_t block[8] = {0xff, 0xff, 0x00, 0xf8, 0x55, 0x55, 0x55, 0x55};
    std::memcpy(blocks.data() + i, block, sizeof(block));
  }
  expectLight(std::move(blocks), "BC1");
  // Hap Q's, which are taken by way of the CPU.
  expectLight(PhImage(16, 16, PhPixelFormat::BC3_YCoCg), "YCoCg");
}

// From a file: mid grey of S-Log3, code 420 of 1023, in a movie that says it is
// video range as such files do. All ten bits have to arrive, and be read as the
// codes they are.
TEST_F(PhYuvTextureRender, ATenBitMovieInALogIsItsLight) {
  constexpr int kCode = 420;
  const auto dir =
      std::filesystem::temp_directory_path() / "PhYuvTextureRender";
  std::filesystem::create_directories(dir);
  const auto path = dir / "log.mp4";
  if (!PhTestMovies::write(path,
                           PhTestMovies::grey(kCode, PhPixelFormat::P010)))
    GTEST_SKIP() << "no 10-bit HEVC encoder here";
  const auto reading = std::make_shared<PhVideoReading>();
  reading->set({logCurve(), PhVideoLevels::Full});
  PhMediaPlayer movie;
  movie.setSourcePath(PhFilePath::toUtf8(path));
  movie.setAcceptCompressedVideo(true);
  movie.setReading(reading);
  if (!movie.open())
    GTEST_SKIP() << "no decoder for the test movie";
  PhVideoFrame frame;
  for (int i = 0; i < 1000 && !frame.isValid(); ++i) {
    frame = movie.acquireFrame();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(frame.image);
  if (frame.image->format() != PhPixelFormat::P010)
    GTEST_SKIP() << "the decoder here hands out eight bits";
  TestTexture texture;
  ASSERT_TRUE(texture.uploadImageToGpu(*frame.image));
  std::vector<uint16_t> halves(static_cast<size_t>(frame.width) * frame.height *
                               4);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, halves.data()));
  const auto light = [&](float code) {
    const float signal = code / 1023.0f;
    return (*reading->get().light)({signal, signal, signal}).g;
  };
  const float got = halfToFloat(halves[(size_t(frame.height) / 2 * frame.width +
                                        size_t(frame.width) / 2) *
                                           4 +
                                       1]);
  // An encoder may be a code off; eight bits would be up to two.
  EXPECT_GT(got, light(kCode - 1.2f));
  EXPECT_LT(got, light(kCode + 1.2f));
  movie.close();
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);
}

TEST(PhYuvImage, TenBitLayouts) {
  // P010 is NV12 in 16-bit samples; v210 a row of whole groups of six.
  EXPECT_TRUE(phIsYuvFormat(PhPixelFormat::P010));
  EXPECT_TRUE(phIsYuvFormat(PhPixelFormat::V210));
  EXPECT_FALSE(phIsFloatFormat(PhPixelFormat::R16));
  EXPECT_EQ(phImagePlaneCount(PhPixelFormat::P010), 2);
  EXPECT_EQ(phImagePlaneFormat(PhPixelFormat::P010, 1), PhPixelFormat::RG16);
  EXPECT_EQ(phImagePlaneOffset(5, 3, PhPixelFormat::P010, 1), 30u);
  EXPECT_EQ(phImageByteSize(5, 3, PhPixelFormat::P010), 30u + 3 * 2 * 4);
  EXPECT_EQ(phImagePlaneCount(PhPixelFormat::V210), 1);
  EXPECT_EQ(phImagePlaneWidth(7, PhPixelFormat::V210, 0), 4); // 2 groups
  EXPECT_EQ(phImageRowBytes(6, PhPixelFormat::V210), 16u);
  EXPECT_EQ(phImageRowBytes(7, PhPixelFormat::V210), 32u);
  EXPECT_EQ(PhImage(1920, 2, PhPixelFormat::V210).totalBytes(), 5120u * 2);
}

TEST(PhYuvImage, CpuConversionOfTenBitFrames) {
  for (const PhYuvEncoding &encoding : kEncodings)
    for (const Rgb &rgb : kColours)
      for (const bool v210 : {false, true}) {
        const PhImage image = v210 ? solidV210(7, 4, rgb, encoding)
                                   : solidP010(7, 4, rgb, encoding);
        PhImage rgba;
        ASSERT_TRUE(phConvertYuvImage(image, rgba));
        for (const int x : {0, 5, 6}) {
          const uint8_t *p = rgba.data() + (2 * 7 + x) * 4;
          EXPECT_NEAR(p[0], rgb.r, 3)
              << int(image.format()) << " matrix " << int(encoding.matrix);
          EXPECT_NEAR(p[1], rgb.g, 3) << int(image.format());
          EXPECT_NEAR(p[2], rgb.b, 3) << int(image.format());
        }
      }
}

TEST_F(PhYuvTextureRender, GpuResolvesTenBitFrames) {
  for (const PhYuvEncoding &encoding : kEncodings)
    for (const Rgb &rgb : kColours) {
      for (const bool v210 : {false, true}) {
        const PhImage image = v210 ? solidV210(15, 9, rgb, encoding)
                                   : solidP010(15, 9, rgb, encoding);
        const std::vector<uint8_t> pixels = resolveOnGpu(image);
        ASSERT_FALSE(pixels.empty()) << "v210 " << v210;
        for (const int x : {6, 7, 14}) {
          const uint8_t *p = pixels.data() + (4 * 15 + x) * 4;
          EXPECT_NEAR(p[0], rgb.r, 2) << "v210 " << v210 << " matrix "
                                      << int(encoding.matrix) << " x " << x;
          EXPECT_NEAR(p[1], rgb.g, 2) << "v210 " << v210 << " x " << x;
          EXPECT_NEAR(p[2], rgb.b, 2) << "v210 " << v210 << " x " << x;
          EXPECT_EQ(p[3], 255);
        }
      }
    }
}

TEST_F(PhYuvTextureRender, V210PixelsTakeTheirOwnTenBitLuma) {
  // Grey, a different 10-bit luma at every pixel of an odd width across
  // three groups, read into linear light: each pixel unpacks its own sample,
  // all ten bits of it (steps of one code are a quarter of an 8-bit one).
  constexpr int kWidth = 13;
  PhImage image(kWidth, 1, PhPixelFormat::V210);
  image.setYuvEncoding({PhYuvMatrix::BT709, false});
  image.setColorSpace({PhColorPrimaries::BT709, PhColorTransfer::Pq});
  for (int x = 0; x < 18; ++x) {
    uint8_t *group = image.data() + x / 6 * 16;
    setV210Sample(group, (x % 6) * 2 + 1, 400 + x); // luma
    if (x % 2 == 0) {
      setV210Sample(group, (x % 6) / 2 * 4, 512);     // Cb
      setV210Sample(group, (x % 6) / 2 * 4 + 2, 512); // Cr
    }
  }
  const int w = kWidth;
  auto groups = makeTexture(PhGpuTextureFormat::RGBA16, (w + 5) / 6 * 2, 1,
                            PhGpuTextureUsage::Sampler);
  auto target =
      makeTexture(PhGpuTextureFormat::RGBA16F, w, 1,
                  PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget);
  auto sampler = _device->newSampler();
  ASSERT_TRUE(groups && target && sampler->create());
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(groups->uploadFromImage(*commandBuffer, image));
  ASSERT_TRUE(PhYuvResolver::resolveV210(*commandBuffer, *groups, *sampler,
                                         image.yuvEncoding(), *target,
                                         image.colorSpace()));
  std::vector<uint16_t> halves(w * 4);
  ASSERT_TRUE(target->download(*commandBuffer, halves.data()));
  for (int x = 0; x < w; ++x) {
    const float signal = (400 + x - 64) / 876.0f;
    const float expected = phPqToNits(signal) / kPhReferenceWhiteNits;
    const float actual = halfToFloat(halves[x * 4 + 1]);
    // Half floats carry 11 bits; one 10-bit PQ code here is about 1%.
    EXPECT_NEAR(actual, expected, expected * 0.004f) << "x " << x;
  }
}

TEST_F(PhYuvTextureRender, SwitchesBetweenNv12AndUyvy) {
  // A texture fed a file's NV12 and then a card's UYVY (its source changed)
  // rebuilds its staging textures for the other layout.
  TestTexture texture;
  const PhYuvEncoding bt709{PhYuvMatrix::BT709, false};
  ASSERT_TRUE(texture.uploadImageToGpu(solidNv12(16, 16, {255, 0, 0}, bt709)));
  ASSERT_TRUE(texture.uploadImageToGpu(solidUyvy(16, 16, {0, 255, 0}, bt709)));
  ASSERT_TRUE(texture.uploadImageToGpu(solidNv12(16, 16, {0, 0, 255}, bt709)));
  std::vector<uint8_t> pixels(16 * 16 * 4, 0);
  auto commandBuffer = _device->acquireCommandBuffer();
  ASSERT_TRUE(commandBuffer);
  ASSERT_TRUE(texture.gpuTexture()->download(*commandBuffer, pixels.data()));
  EXPECT_NEAR(pixels[0], 0, 2);
  EXPECT_NEAR(pixels[1], 0, 2);
  EXPECT_NEAR(pixels[2], 255, 2);
}
