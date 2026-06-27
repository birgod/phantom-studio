#include "PhImageOps.hpp"
#include "PhImage.hpp"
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
