#include "core/PhImageOps.hpp"

#include "core/PhImage.hpp"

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

TEST(PhImageOpsTest, ConvertRejectsFloat) {
  PhImage img(2, 2, PhPixelFormat::RGBA32F);
  EXPECT_EQ(PhImageOps::convert(img, PhPixelFormat::RGBA8), nullptr);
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
