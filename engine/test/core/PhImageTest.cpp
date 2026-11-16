#include "core/PhImage.hpp"

#include <gtest/gtest.h>

TEST(PhImageTest, FormatHelpers) {
  EXPECT_EQ(phChannelCount(PhPixelFormat::R8), 1);
  EXPECT_EQ(phChannelCount(PhPixelFormat::RGB8), 3);
  EXPECT_EQ(phChannelCount(PhPixelFormat::RGBA8), 4);
  EXPECT_EQ(phChannelCount(PhPixelFormat::BGRA8), 4);
  EXPECT_EQ(phChannelCount(PhPixelFormat::RGBA32F), 4);

  EXPECT_EQ(phBytesPerPixel(PhPixelFormat::RGBA8), 4);
  EXPECT_EQ(phBytesPerPixel(PhPixelFormat::RGBA32F), 16);
  EXPECT_EQ(phBytesPerPixel(PhPixelFormat::R32F), 4);

  EXPECT_TRUE(phIsFloatFormat(PhPixelFormat::RGBA32F));
  EXPECT_FALSE(phIsFloatFormat(PhPixelFormat::RGBA8));

  EXPECT_TRUE(phHasAlpha(PhPixelFormat::RGBA8));
  EXPECT_FALSE(phHasAlpha(PhPixelFormat::RGB8));
}

TEST(PhImageTest, LegacyFormatValuesPreserved) {
  // The alias and underlying values must stay backward compatible.
  EXPECT_EQ(static_cast<int>(PhImage::Format::R8), 1);
  EXPECT_EQ(static_cast<int>(PhImage::Format::RGB8), 3);
  EXPECT_EQ(static_cast<int>(PhImage::Format::RGBA8), 4);
}

TEST(PhImageTest, FloatImageSizing) {
  PhImage img(4, 2, PhPixelFormat::RGBA32F);
  EXPECT_TRUE(img.isValid());
  EXPECT_EQ(img.channels(), 4);
  EXPECT_EQ(img.bytesPerPixel(), 16);
  EXPECT_EQ(img.totalBytes(), static_cast<size_t>(4 * 2 * 16));
}

TEST(PhImageTest, PngEncodeDecodeRoundTrip) {
  PhImage img(8, 6, PhPixelFormat::RGBA8);
  img.fill(10, 20, 30, 40);
  img.setPixel(3, 2, PhColor(1.0f, 0.0f, 0.0f, 1.0f));

  PhByteArray encoded;
  ASSERT_TRUE(img.encode("png", encoded));
  ASSERT_FALSE(encoded.empty());

  PhImage decoded(encoded.data(), encoded.size());
  ASSERT_TRUE(decoded.isValid());
  EXPECT_EQ(decoded.width(), 8);
  EXPECT_EQ(decoded.height(), 6);
  EXPECT_EQ(decoded.format(), PhPixelFormat::RGBA8);

  const PhColor px = decoded.getPixel(3, 2);
  EXPECT_NEAR(px.r, 1.0f, 0.01f);
  EXPECT_NEAR(px.g, 0.0f, 0.01f);
}

TEST(PhImageTest, JpegEncodeProducesData) {
  PhImage img(16, 16, PhPixelFormat::RGB8);
  img.fill(120, 60, 200);

  PhByteArray encoded;
  ASSERT_TRUE(img.encode("jpg", encoded));
  ASSERT_GE(encoded.size(), 2u);
  // JPEG SOI marker.
  EXPECT_EQ(encoded[0], 0xFF);
  EXPECT_EQ(encoded[1], 0xD8);
}

// ⚠️ libjpeg's own error handler calls exit(): the test would end the run.
TEST(PhImageTest, ACorruptJpegFailsRatherThanEndingTheProcess) {
  const uint8_t noImage[] = {0xff, 0xd8, 0x01, 0xff, 0xd9};
  PhImage image;
  EXPECT_FALSE(image.load(noImage, sizeof noImage));

  PhImage source(32, 32, PhPixelFormat::RGB8);
  source.fill(10, 20, 30, 255);
  PhByteArray encoded;
  ASSERT_TRUE(source.encode("jpg", encoded));
  // Only the start of the header, as a cut-off transfer leaves it.
  EXPECT_FALSE(image.load(encoded.data(), 8));
  // And it still reads what is whole, after those.
  EXPECT_TRUE(image.load(encoded.data(), encoded.size()));
  EXPECT_EQ(image.width(), 32);
}

TEST(PhImageTest, JpegRejectsAlpha) {
  PhImage img(4, 4, PhPixelFormat::RGBA8);
  img.fill(1, 2, 3, 4);
  PhByteArray encoded;
  EXPECT_FALSE(img.encode("jpg", encoded));
}
