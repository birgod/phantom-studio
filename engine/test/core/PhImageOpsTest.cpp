#include "core/PhImageOps.hpp"

#include "core/PhColorSpace.hpp"
#include "core/PhImage.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <utility>

#include <gtest/gtest.h>

TEST(PhImageOpsTest, CropExtractsRegion) {
  PhImage img(4, 4, PhPixelFormat::RGBA8);
  img.fill(0, 0, 0, 255);
  img.setPixel(1, 1, PhColor(1.0f, 0.0f, 0.0f, 1.0f));

  auto cropped = PhImageOps::crop(img, 1, 1, 2, 2);
  ASSERT_TRUE(cropped && cropped->isValid());
  EXPECT_EQ(cropped->width(), 2);
  EXPECT_EQ(cropped->height(), 2);
  const PhColor px = cropped->getPixel(0, 0);
  EXPECT_NEAR(px.r, 1.0f, 0.01f);
}

TEST(PhImageOpsTest, CropClampsOutOfBounds) {
  PhImage img(4, 4, PhPixelFormat::RGBA8);
  img.fill(255, 255, 255, 255);
  // Region partly outside: out-of-bounds pixels stay zero.
  auto cropped = PhImageOps::crop(img, 3, 3, 2, 2);
  ASSERT_TRUE(cropped);
  EXPECT_EQ(cropped->getPixel(0, 0).a, 1.0f); // (3,3) in bounds
  EXPECT_EQ(cropped->getPixel(1, 1).a, 0.0f); // (4,4) out of bounds -> zero
}

TEST(PhImageOpsTest, ResizeChangesDimensions) {
  PhImage img(2, 2, PhPixelFormat::RGBA8);
  img.fill(10, 20, 30, 255);

  auto up = PhImageOps::resize(img, 8, 6, PhImageOps::ResizeFilter::Bilinear);
  ASSERT_TRUE(up && up->isValid());
  EXPECT_EQ(up->width(), 8);
  EXPECT_EQ(up->height(), 6);
  const PhColor px = up->getPixel(4, 3);
  EXPECT_NEAR(px.r, PhColor::byteToFloat(10), 0.02f);

  auto down = PhImageOps::resize(img, 1, 1, PhImageOps::ResizeFilter::Nearest);
  ASSERT_TRUE(down);
  EXPECT_EQ(down->width(), 1);
}

TEST(PhImageOpsTest, ConvertRgbToGrayAndBack) {
  PhImage img(2, 1, PhPixelFormat::RGB8);
  img.fill(255, 0, 0); // pure red

  auto gray = PhImageOps::convert(img, PhPixelFormat::R8);
  ASSERT_TRUE(gray && gray->isValid());
  EXPECT_EQ(gray->format(), PhPixelFormat::R8);
  // Luminance of pure red ~ 0.299.
  EXPECT_NEAR(gray->getPixel(0, 0).r, 0.299f, 0.02f);

  auto rgba = PhImageOps::convert(img, PhPixelFormat::RGBA8);
  ASSERT_TRUE(rgba);
  EXPECT_EQ(rgba->format(), PhPixelFormat::RGBA8);
  EXPECT_NEAR(rgba->getPixel(0, 0).a, 1.0f, 0.01f);
}

TEST(PhImageOpsTest, ConvertRejectsNumbersThatAreNoPicture) {
  for (const auto format : {PhPixelFormat::R32F, PhPixelFormat::RG32F}) {
    PhImage img(2, 2, format);
    EXPECT_EQ(PhImageOps::convert(img, PhPixelFormat::RGBA8), nullptr);
  }
}

// By way of a table, but as phToneMapToSdr has it.
TEST(PhImageOpsTest, LightIsConvertedAsItIsTonedDownEverywhere) {
  constexpr int kWidth = 512;
  PhImage light(kWidth, 1, PhPixelFormat::RGBA32F);
  light.setColorSpace({.transfer = PhColorTransfer::Linear});
  auto *values = reinterpret_cast<float *>(light.data());
  for (int x = 0; x < kWidth; ++x) {
    const float bright = std::pow(2.0f, x / 16.0f - 14.0f); // to 200000
    const float pixel[4] = {bright, bright * 0.4f, bright * -0.1f, 1.0f};
    std::copy_n(pixel, 4, values + x * 4);
  }
  const auto sdr = PhImageOps::convert(light, PhPixelFormat::RGBA8);
  ASSERT_TRUE(sdr);
  for (int x = 0; x < kWidth; ++x) {
    const float *in = values + x * 4;
    const PhRgbF wanted = phToneMapToSdr({in[0], in[1], in[2]});
    const uint8_t *out = sdr->data() + x * 4;
    EXPECT_NEAR(out[0], std::pow(wanted.r, 1.0f / 2.2f) * 255.0f, 1.0f) << x;
    // The largest half is 65504: past it only the hue is off, by little.
    if (in[0] < 65504.0f)
      EXPECT_NEAR(out[1], std::pow(wanted.g, 1.0f / 2.2f) * 255.0f, 1.0f) << x;
    EXPECT_EQ(out[2], 0) << x;
  }
}

TEST(PhImageOpsTest, BlendNormalOpaqueReplacesBase) {
  PhImage base(2, 2, PhPixelFormat::RGBA8);
  base.fill(0, 0, 0, 255);
  PhImage over(2, 2, PhPixelFormat::RGBA8);
  over.fill(255, 255, 255, 255);

  auto out = PhImageOps::blend(base, over, PhImageOps::BlendMode::Normal, 1.0f);
  ASSERT_TRUE(out && out->isValid());
  EXPECT_NEAR(out->getPixel(0, 0).r, 1.0f, 0.01f);
}

TEST(PhImageOpsTest, BlendOpacityHalf) {
  PhImage base(1, 1, PhPixelFormat::RGBA8);
  base.fill(0, 0, 0, 255);
  PhImage over(1, 1, PhPixelFormat::RGBA8);
  over.fill(255, 255, 255, 255);

  auto out = PhImageOps::blend(base, over, PhImageOps::BlendMode::Normal, 0.5f);
  ASSERT_TRUE(out);
  EXPECT_NEAR(out->getPixel(0, 0).r, 0.5f, 0.02f);
}

// Every pair of 8-bit formats, each pixel as read in its own layout: red,
// green, blue (alpha 255 where there is none), grey as 0.299 / 0.587 / 0.114.
TEST(PhImageOps, ConvertMovesEveryChannelToItsPlaceInEveryPair) {
  using F = PhPixelFormat;
  struct Layout {
    F format;
    int channels, r, g, b, a;
  };
  const Layout layouts[] = {{F::R8, 1, 0, 0, 0, -1},
                            {F::RGB8, 3, 0, 1, 2, -1},
                            {F::RGBA8, 4, 0, 1, 2, 3},
                            {F::BGR8, 3, 2, 1, 0, -1},
                            {F::BGRA8, 4, 2, 1, 0, 3}};
  for (const Layout &from : layouts) {
    PhImage src(5, 3, from.format);
    for (size_t i = 0; i < src.totalBytes(); ++i)
      src.data()[i] = static_cast<uint8_t>(i * 37 + 11);
    for (const Layout &to : layouts) {
      const auto dst = PhImageOps::convert(src, to.format);
      ASSERT_TRUE(dst) << int(from.format) << " -> " << int(to.format);
      for (int i = 0; i < 15; ++i) {
        const uint8_t *s = src.data() + i * from.channels;
        const int r = s[from.r], g = s[from.g], b = s[from.b];
        const int a = from.a >= 0 ? s[from.a] : 255;
        const uint8_t *d = dst->data() + i * to.channels;
        if (to.channels == 1) {
          EXPECT_EQ(d[0], (r * 299 + g * 587 + b * 114) / 1000);
          continue;
        }
        EXPECT_EQ(d[to.r], r);
        EXPECT_EQ(d[to.g], g);
        EXPECT_EQ(d[to.b], b);
        if (to.a >= 0)
          EXPECT_EQ(d[to.a], a);
      }
    }
  }
}

// ── The faster loops give what the plain ones gave ──────────────────────────
// resize and blend were rewritten for speed (formats and modes chosen outside
// the loop, columns worked out once). These are the loops they replaced, kept
// as the definition: every pixel must come out the same.
namespace reference {

const PhPixelFormat kFormats[] = {PhPixelFormat::R8,   PhPixelFormat::RG8,
                                  PhPixelFormat::RGB8, PhPixelFormat::RGBA8,
                                  PhPixelFormat::BGR8, PhPixelFormat::BGRA8};

PhImage noise(int width, int height, PhPixelFormat format, uint32_t seed) {
  PhImage image(width, height, format);
  for (size_t i = 0; i < image.totalBytes(); ++i) {
    seed = seed * 1664525u + 1013904223u;
    image.data()[i] = static_cast<uint8_t>(seed >> 24);
  }
  return image;
}

PhImage resize(const PhImage &src, int width, int height, bool bilinear) {
  const int bpp = src.bytesPerPixel();
  const int srcW = src.width();
  const int srcH = src.height();
  PhImage dst(width, height, src.format());
  const uint8_t *sp = src.data();
  uint8_t *dp = dst.data();
  if (!bilinear) {
    for (int y = 0; y < height; ++y) {
      const int sy = std::min(srcH - 1, y * srcH / height);
      for (int x = 0; x < width; ++x) {
        const int sx = std::min(srcW - 1, x * srcW / width);
        std::memcpy(dp + (static_cast<size_t>(y) * width + x) * bpp,
                    sp + (static_cast<size_t>(sy) * srcW + sx) * bpp, bpp);
      }
    }
    return dst;
  }
  const float scaleX = srcW > 1 ? static_cast<float>(srcW - 1) / width : 0.0f;
  const float scaleY = srcH > 1 ? static_cast<float>(srcH - 1) / height : 0.0f;
  for (int y = 0; y < height; ++y) {
    const float fy = (y + 0.5f) * scaleY;
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(srcH - 1, y0 + 1);
    const float wy = fy - y0;
    for (int x = 0; x < width; ++x) {
      const float fx = (x + 0.5f) * scaleX;
      const int x0 = static_cast<int>(fx);
      const int x1 = std::min(srcW - 1, x0 + 1);
      const float wx = fx - x0;
      uint8_t *out = dp + (static_cast<size_t>(y) * width + x) * bpp;
      for (int c = 0; c < bpp; ++c) {
        const float p00 = sp[(static_cast<size_t>(y0) * srcW + x0) * bpp + c];
        const float p10 = sp[(static_cast<size_t>(y0) * srcW + x1) * bpp + c];
        const float p01 = sp[(static_cast<size_t>(y1) * srcW + x0) * bpp + c];
        const float p11 = sp[(static_cast<size_t>(y1) * srcW + x1) * bpp + c];
        const float top = p00 + (p10 - p00) * wx;
        const float bot = p01 + (p11 - p01) * wx;
        out[c] = static_cast<uint8_t>(std::lround(top + (bot - top) * wy));
      }
    }
  }
  return dst;
}

// Times the reciprocal, as the SIMD kernel does: the one place its blend
// differs from a division.
float unit(uint8_t v) { return static_cast<float>(v) * (1.0f / 255.0f); }
uint8_t byte(float v) {
  return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

// Both RGBA8; the result is base's size.
PhImage blend(const PhImage &b, const PhImage &o, PhImageOps::BlendMode mode,
              float opacity) {
  PhImage dst(b.width(), b.height(), PhPixelFormat::RGBA8);
  std::memcpy(dst.data(), b.data(), b.totalBytes());
  opacity = std::clamp(opacity, 0.0f, 1.0f);
  for (int y = 0; y < std::min(b.height(), o.height()); ++y)
    for (int x = 0; x < std::min(b.width(), o.width()); ++x) {
      const uint8_t *bp =
          b.data() + (static_cast<size_t>(y) * b.width() + x) * 4;
      const uint8_t *op =
          o.data() + (static_cast<size_t>(y) * o.width() + x) * 4;
      uint8_t *out = dst.data() + (static_cast<size_t>(y) * b.width() + x) * 4;
      const float a = unit(op[3]) * opacity;
      for (int c = 0; c < 3; ++c) {
        const float bc = unit(bp[c]);
        const float oc = unit(op[c]);
        float blended = oc;
        switch (mode) {
        case PhImageOps::BlendMode::Add:
          blended = std::min(1.0f, bc + oc);
          break;
        case PhImageOps::BlendMode::Multiply:
          blended = bc * oc;
          break;
        case PhImageOps::BlendMode::Screen:
          blended = 1.0f - (1.0f - bc) * (1.0f - oc);
          break;
        default:
          break;
        }
        out[c] = byte(blended * a + bc * (1.0f - a));
      }
      out[3] = byte(a + unit(bp[3]) * (1.0f - a));
    }
  return dst;
}

void expectSamePixels(const PhImage &expected, const PhImage &actual,
                      const std::string &what) {
  ASSERT_EQ(expected.width(), actual.width()) << what;
  ASSERT_EQ(expected.height(), actual.height()) << what;
  ASSERT_EQ(expected.format(), actual.format()) << what;
  for (size_t i = 0; i < expected.totalBytes(); ++i)
    ASSERT_EQ(expected.data()[i], actual.data()[i])
        << what << ", byte " << i << " of " << expected.totalBytes();
}

} // namespace reference

TEST(PhImageOpsTest, ResizeGivesWhatThePlainLoopGave) {
  const std::pair<int, int> sizes[] = {{1, 1}, {7, 5}, {64, 48}, {333, 211}};
  uint32_t seed = 1;
  for (PhPixelFormat format : reference::kFormats)
    for (auto [w, h] : sizes)
      for (auto [tw, th] : sizes) {
        const PhImage src = reference::noise(w, h, format, ++seed);
        for (bool bilinear : {true, false}) {
          auto out =
              PhImageOps::resize(src, tw, th,
                                 bilinear ? PhImageOps::ResizeFilter::Bilinear
                                          : PhImageOps::ResizeFilter::Nearest);
          ASSERT_TRUE(out);
          reference::expectSamePixels(
              reference::resize(src, tw, th, bilinear), *out,
              std::format("{} {}x{} -> {}x{} {}", phChannelCount(format), w, h,
                          tw, th, bilinear ? "bilinear" : "nearest"));
        }
      }
}

TEST(PhImageOpsTest, BlendGivesWhatThePlainLoopGave) {
  using PhImageOps::BlendMode;
  const std::pair<int, int> overSizes[] = {{1, 1}, {97, 61}, {131, 89}};
  uint32_t seed = 100;
  for (BlendMode mode : {BlendMode::Normal, BlendMode::Add, BlendMode::Multiply,
                         BlendMode::Screen})
    for (float opacity : {0.0f, 0.37f, 1.0f, 1.5f})
      for (auto [ow, oh] : overSizes) {
        const PhImage base =
            reference::noise(113, 79, PhPixelFormat::RGBA8, ++seed);
        const PhImage over =
            reference::noise(ow, oh, PhPixelFormat::RGBA8, ++seed);
        auto out = PhImageOps::blend(base, over, mode, opacity);
        ASSERT_TRUE(out);
        reference::expectSamePixels(reference::blend(base, over, mode, opacity),
                                    *out,
                                    std::format("mode {} opacity {} over {}x{}",
                                                int(mode), opacity, ow, oh));
      }
}
