#include "core/PhImage.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImageOps.hpp"

#include <vector>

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

// Whatever order and kind its numbers are in, a pixel is the colour it was set
// to, and the ones beside it are left alone.
TEST(PhImageTest, APixelIsReadAsItWasSet) {
  for (const PhPixelFormat format :
       {PhPixelFormat::RGB8, PhPixelFormat::RGBA8, PhPixelFormat::BGR8,
        PhPixelFormat::BGRA8, PhPixelFormat::RGBA16F, PhPixelFormat::RGBA32F}) {
    SCOPED_TRACE(static_cast<int>(format));
    PhImage picture(4, 3, format);
    picture.setPixel(2, 1, PhColor(0.2f, 0.4f, 0.8f, 0.6f));
    const PhColor set = picture.getPixel(2, 1);
    EXPECT_NEAR(set.r, 0.2f, 0.5f / 255.0f + 1e-6f);
    EXPECT_NEAR(set.g, 0.4f, 0.5f / 255.0f + 1e-6f);
    EXPECT_NEAR(set.b, 0.8f, 0.5f / 255.0f + 1e-6f);
    EXPECT_NEAR(set.a, phHasAlpha(format) ? 0.6f : 1.0f, 0.5f / 255.0f + 1e-6f);
    for (const int x : {1, 3})
      EXPECT_EQ(picture.getPixel(x, 1).g, 0.0f);
  }
  // Brighter than white stays so where there is room for it.
  PhImage light(1, 1, PhPixelFormat::RGBA32F);
  light.setPixel(0, 0, PhColor(4.5f, -0.25f, 0.0f, 1.0f));
  EXPECT_EQ(light.getPixel(0, 0).r, 4.5f);
  EXPECT_EQ(light.getPixel(0, 0).g, -0.25f);
  // Blue first in the bytes.
  PhImage swapped(1, 1, PhPixelFormat::BGRA8);
  swapped.setPixel(0, 0, PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  EXPECT_EQ(swapped.data()[0], 255);
  EXPECT_EQ(swapped.data()[2], 0);
}

TEST(PhImageTest, PngEncodeDecodeRoundTrip) {
  PhImage img(8, 6, PhPixelFormat::RGBA8);
  img.fill(10, 20, 30, 40);
  img.setPixel(3, 2, PhColor(1.0f, 0.0f, 0.0f, 1.0f));

  PhByteArray encoded;
  ASSERT_TRUE(PhEncodeImage(img, "png", encoded));
  ASSERT_FALSE(encoded.empty());

  PhImage decoded;
  PhDecodeImage(encoded.data(), encoded.size(), decoded);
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
  ASSERT_TRUE(PhEncodeImage(img, "jpg", encoded));
  ASSERT_GE(encoded.size(), 2u);
  // JPEG SOI marker.
  EXPECT_EQ(encoded[0], 0xFF);
  EXPECT_EQ(encoded[1], 0xD8);
}

// ⚠️ libjpeg's own error handler calls exit(): the test would end the run.
TEST(PhImageTest, ACorruptJpegFailsRatherThanEndingTheProcess) {
  const uint8_t noImage[] = {0xff, 0xd8, 0x01, 0xff, 0xd9};
  PhImage image;
  EXPECT_FALSE(PhDecodeImage(noImage, sizeof noImage, image));

  PhImage source(32, 32, PhPixelFormat::RGB8);
  source.fill(10, 20, 30, 255);
  PhByteArray encoded;
  ASSERT_TRUE(PhEncodeImage(source, "jpg", encoded));
  // Only the start of the header, as a cut-off transfer leaves it.
  EXPECT_FALSE(PhDecodeImage(encoded.data(), 8, image));
  // And it still reads what is whole, after those.
  EXPECT_TRUE(PhDecodeImage(encoded.data(), encoded.size(), image));
  EXPECT_EQ(image.width(), 32);
}

// A camera's or a screen's pixels, blue first, come back the colours they were.
TEST(PhImageTest, BlueFirstPixelsAreWrittenInOrder) {
  const auto red = PhImage::createSolid(4, 4, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  const auto bgra = PhImageOps::convert(*red, PhPixelFormat::BGRA8);
  ASSERT_TRUE(bgra);
  ASSERT_EQ(bgra->data()[0], 0); // blue
  PhByteArray encoded;
  ASSERT_TRUE(PhEncodeImage(*bgra, "png", encoded));
  PhImage decoded;
  ASSERT_TRUE(PhDecodeImage(encoded.data(), encoded.size(), decoded));
  EXPECT_NEAR(decoded.getPixel(1, 1).r, 1.0f, 0.01f);
  EXPECT_NEAR(decoded.getPixel(1, 1).b, 0.0f, 0.01f);
}

TEST(PhImageTest, TakesPixelsThatFillIt) {
  EXPECT_TRUE(
      PhImage(PhByteArray(2 * 3 * 3), 2, 3, PhPixelFormat::RGB8).isValid());
  EXPECT_FALSE(
      PhImage(PhByteArray(2 * 3 * 3 - 1), 2, 3, PhPixelFormat::RGB8).isValid());
}

TEST(PhImageTest, JpegRejectsAlpha) {
  PhImage img(4, 4, PhPixelFormat::RGBA8);
  img.fill(1, 2, 3, 4);
  PhByteArray encoded;
  EXPECT_FALSE(PhEncodeImage(img, "jpg", encoded));
}

namespace {

// Quadrants a JPEG keeps apart: red, green / blue, white, 32 x 16.
PhByteArray quadrantsJpeg(int orientation, bool littleEndian) {
  PhImage picture(32, 16, PhPixelFormat::RGB8);
  for (int y = 0; y < 16; ++y)
    for (int x = 0; x < 32; ++x)
      picture.setPixel(x, y,
                       y < 8 ? (x < 16 ? PhColor(1.0f, 0.0f, 0.0f)
                                       : PhColor(0.0f, 1.0f, 0.0f))
                             : (x < 16 ? PhColor(0.0f, 0.0f, 1.0f)
                                       : PhColor(1.0f, 1.0f, 1.0f)));
  PhByteArray jpeg;
  EXPECT_TRUE(PhEncodeImage(picture, "jpg", jpeg));
  if (orientation == 0)
    return jpeg;
  // An APP1 with one IFD0 entry, Orientation, right after the SOI.
  const auto o = static_cast<uint8_t>(orientation);
  std::vector<uint8_t> tiff =
      littleEndian ? std::vector<uint8_t>{'I',  'I',  42, 0, 8, 0, 0, 0, 1, 0,
                                          0x12, 0x01, 3,  0, 1, 0, 0, 0, o, 0,
                                          0,    0,    0,  0, 0, 0, 0, 0}
                   : std::vector<uint8_t>{'M',  'M',  0, 42, 0, 0, 0, 8, 0, 1,
                                          0x01, 0x12, 0, 3,  0, 0, 0, 1, 0, o,
                                          0,    0,    0, 0,  0, 0, 0, 0};
  std::vector<uint8_t> app1 = {'E', 'x', 'i', 'f', 0, 0};
  app1.insert(app1.end(), tiff.begin(), tiff.end());
  const size_t length = app1.size() + 2;
  const uint8_t head[] = {0xFF,
                          0xD8,
                          0xFF,
                          0xE1,
                          static_cast<uint8_t>(length >> 8),
                          static_cast<uint8_t>(length & 0xFF)};
  PhByteArray out(head, sizeof head);
  out.append(app1.data(), app1.size());
  out.append(jpeg.data() + 2, jpeg.size() - 2);
  return out;
}

// Which quadrant colour the middle of each quadrant of `image` is: "RGBW".
std::string quadrantsOf(const PhImage &image) {
  std::string seen;
  const int w = image.width(), h = image.height();
  for (const auto [x, y] :
       {std::pair{w / 4, h / 4}, std::pair{3 * w / 4, h / 4},
        std::pair{w / 4, 3 * h / 4}, std::pair{3 * w / 4, 3 * h / 4}}) {
    const PhColor c = image.getPixel(x, y);
    seen += c.r > 0.5f && c.g > 0.5f ? 'W'
            : c.r > 0.5f             ? 'R'
            : c.g > 0.5f             ? 'G'
                                     : 'B';
  }
  return seen;
}

} // namespace

// A phone's photo is stored as its sensor saw it, with EXIF saying how to
// turn it; it is read turned, as a photo viewer shows it.
TEST(PhImageTest, AJpegIsTurnedAsItsExifSays) {
  PhImage image;
  ASSERT_TRUE(PhDecodeImage(quadrantsJpeg(0, false).data(),
                            quadrantsJpeg(0, false).size(), image));
  EXPECT_EQ(quadrantsOf(image), "RGBW");
  struct Case {
    int orientation;
    bool little;
    int width;
    const char *seen;
  };
  for (const Case &c :
       {Case{1, false, 32, "RGBW"}, Case{2, true, 32, "GRWB"},
        Case{3, false, 32, "WBGR"}, Case{4, true, 32, "BWRG"},
        Case{5, false, 16, "RBGW"}, Case{6, true, 16, "BRWG"},
        Case{7, false, 16, "WGBR"}, Case{8, true, 16, "GWRB"}}) {
    const PhByteArray jpeg = quadrantsJpeg(c.orientation, c.little);
    ASSERT_TRUE(PhDecodeImage(jpeg.data(), jpeg.size(), image))
        << c.orientation;
    EXPECT_EQ(image.width(), c.width) << c.orientation;
    EXPECT_EQ(image.height(), c.width == 32 ? 16 : 32) << c.orientation;
    EXPECT_EQ(quadrantsOf(image), c.seen) << c.orientation;
  }
  // Asked not to: as stored.
  const PhByteArray jpeg = quadrantsJpeg(6, false);
  ASSERT_TRUE(PhDecodeImage(jpeg.data(), jpeg.size(), image, {},
                            {{"exifOrientation", PhVariant(false)}}));
  EXPECT_EQ(image.width(), 32);
  EXPECT_EQ(quadrantsOf(image), "RGBW");
}
