#include <asset/PhAsset.hpp>
#include <asset/PhAssetMeta.hpp>
#include <asset/preview/PhImagePreviewProvider.hpp>
#include <codec/PhCodecs.hpp>
#include <codec/image/impl/PhExrWriter.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/image/PhImageLoadNode.hpp>
#include <math/PhHalf.hpp>
#include <os/PhFile.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/texture/PhImageTextureResource.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Pictures of light: EXR and Radiance files. The ones in data/ were written by
// OpenImageIO, so what is read here is another program's idea of the formats.
namespace {

std::string dataFile(const std::string &name) {
  return std::string(PH_CORE_TEST_DATA) + "/light_" + name;
}

std::array<float, 4> at(const PhImage &image, int x, int y) {
  std::array<uint16_t, 4> halves;
  std::memcpy(halves.data(), image.data() + (size_t(y) * image.width() + x) * 8,
              8);
  return {phHalfToFloat(halves[0]), phHalfToFloat(halves[1]),
          phHalfToFloat(halves[2]), phHalfToFloat(halves[3])};
}

// What the ramps in data/ hold.
std::array<float, 3> ramp(int x, int y) {
  return {x / 8.0f, y / 4.0f, (x + y) / 16.0f};
}

void expectRamp(const PhImage &image, float tolerance, int left = 0,
                int top = 0) {
  for (int y = 0; y < 20; ++y)
    for (int x = 0; x < 24; ++x) {
      const auto pixel = at(image, x + left, y + top);
      const auto wanted = ramp(x, y);
      for (size_t c = 0; c < 3; ++c)
        ASSERT_NEAR(pixel[c], wanted[c], tolerance)
            << x << ", " << y << " channel " << c;
      ASSERT_EQ(pixel[3], 1.0f);
    }
}

void expectLight(const PhImage &image, int width, int height) {
  ASSERT_EQ(image.width(), width);
  ASSERT_EQ(image.height(), height);
  ASSERT_EQ(image.format(), PhPixelFormat::RGBA16F);
  EXPECT_EQ(image.colorSpace().transfer, PhColorTransfer::Linear);
}

PhByteArray bytesOf(const std::string &path) {
  PhFile file(path);
  EXPECT_TRUE(file.open(PhFile::ReadOnly)) << path;
  const auto bytes = file.readAllBytes();
  return PhByteArray(bytes.data(), bytes.size());
}

class PhExrKindTest
    : public ::testing::TestWithParam<std::pair<const char *, float>> {};

} // namespace

TEST_P(PhExrKindTest, HasEveryPixelWhereItWas) {
  const auto [name, tolerance] = GetParam();
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile(std::string(name) + ".exr"), image));
  expectLight(image, 24, 20);
  expectRamp(image, tolerance);
}

// By how it is compressed (the last ones lose a little), how exact its numbers
// are, and whether it is in tiles.
INSTANTIATE_TEST_SUITE_P(
    Files, PhExrKindTest,
    ::testing::Values(std::pair{"none", 0.0f}, std::pair{"rle", 0.0f},
                      std::pair{"zips", 0.0f}, std::pair{"zip", 0.0f},
                      std::pair{"piz", 0.0f}, std::pair{"pxr24", 0.0f},
                      std::pair{"htj2k256", 0.0f}, std::pair{"float", 0.0f},
                      std::pair{"tiled", 0.0f}, std::pair{"b44", 0.1f},
                      std::pair{"b44a", 0.1f}, std::pair{"dwaa", 0.1f},
                      std::pair{"dwab", 0.1f}),
    [](const auto &file) { return std::string(file.param.first); });

TEST(PhLightPictureTest, WhatTheEngineWritesItReads) {
  constexpr int kWidth = 700, kHeight = 611; // enough for several threads
  std::vector<uint16_t> pixels(size_t(kWidth) * kHeight * 4);
  for (size_t i = 0; i < pixels.size(); ++i)
    pixels[i] = i % 4 == 3 ? 0x3c00 : uint16_t(i * 7919 % 0x7c00);
  const PhByteArray file =
      phEncodeExr({reinterpret_cast<const uint8_t *>(pixels.data()), kWidth,
                   kHeight, true});
  PhImage image;
  // By its first bytes: nothing says what it is.
  ASSERT_TRUE(PhDecodeImage(file.data(), file.size(), image));
  expectLight(image, kWidth, kHeight);
  EXPECT_EQ(std::memcmp(image.data(), pixels.data(), pixels.size() * 2), 0);
}

TEST(PhLightPictureTest, ASingleChannelIsGrey) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("grey.exr"), image));
  expectLight(image, 24, 20);
  const auto pixel = at(image, 16, 7);
  EXPECT_EQ(pixel, (std::array{2.0f, 2.0f, 2.0f, 1.0f}));
}

TEST(PhLightPictureTest, OfSeveralLayersThePictureIsTaken) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("layers.exr"), image));
  expectRamp(image, 0.0f);
}

TEST(PhLightPictureTest, ColourIsNotScaledByTheAlphaBesideIt) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("alpha.exr"), image));
  const auto pixel = at(image, 8, 12);
  EXPECT_NEAR(pixel[0], 1.0f, 1e-3f);
  EXPECT_NEAR(pixel[1], 3.0f, 1e-3f);
  EXPECT_NEAR(pixel[2], 1.25f, 1e-3f);
  EXPECT_EQ(pixel[3], 0.5f);
}

// A part of a frame, rendered by itself, is where it is in the frame.
TEST(PhLightPictureTest, APartIsInItsPlaceInTheFrame) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("window.exr"), image));
  expectLight(image, 40, 30);
  expectRamp(image, 0.0f, 4, 2);
  EXPECT_EQ(at(image, 0, 0), (std::array{0.0f, 0.0f, 0.0f, 1.0f}));
  EXPECT_EQ(at(image, 39, 29), (std::array{0.0f, 0.0f, 0.0f, 1.0f}));
}

TEST(PhLightPictureTest, ColoursOnOtherPrimariesAreConverted) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("ap1.exr"), image)); // ACEScg
  // White stays white...
  const auto white = at(image, 2, 2);
  for (size_t c = 0; c < 3; ++c)
    EXPECT_NEAR(white[c], 1.0f, 2e-3f);
  // ...and its red is one BT.709 cannot show.
  const auto red = at(image, 0, 0);
  EXPECT_NEAR(red[0], 1.7051f, 5e-3f);
  EXPECT_NEAR(red[1], -0.1302f, 5e-3f);
  EXPECT_NEAR(red[2], -0.0240f, 5e-3f);
}

// Asked for as stored, the numbers are the file's: whoever asks knows what
// they are in.
TEST(PhLightPictureTest, AsStoredItsNumbersAreTheFiles) {
  const PhImageDecodeParams asStored{{"asStored", PhVariant(true)}};
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("ap1.exr"), image, asStored));
  expectLight(image, image.width(), image.height());
  EXPECT_EQ(at(image, 0, 0), (std::array{1.0f, 0.0f, 0.0f, 1.0f}));

  // Radiance on the XYZ axes: a pixel of (1, 1, 1).
  const std::string xyz =
      "#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n\x80\x80\x80\x81";
  const auto *bytes = reinterpret_cast<const uint8_t *>(xyz.data());
  ASSERT_TRUE(PhDecodeImage(bytes, xyz.size(), image, "hdr", asStored));
  EXPECT_EQ(at(image, 0, 0), (std::array{1.0f, 1.0f, 1.0f, 1.0f}));
}

TEST(PhLightPictureTest, AsStoredAFinePngKeepsItsBits) {
  const auto read = [](const char *name, bool stored) {
    PhImage image;
    EXPECT_TRUE(
        PhReadImage(dataFile(name), image, {{"asStored", PhVariant(stored)}}));
    return image;
  };
  using Pixels = std::array<float, 8>; // two of them
  const auto pixels = [](const PhImage &image) {
    Pixels both{};
    EXPECT_EQ(image.format(), PhPixelFormat::RGBA32F);
    EXPECT_EQ(image.width(), 2);
    EXPECT_EQ(image.totalBytes(), sizeof(both));
    if (image.totalBytes() == sizeof(both))
      std::memcpy(both.data(), image.data(), sizeof(both));
    return both;
  };
  constexpr float k = 65535.0f;
  EXPECT_EQ(
      pixels(read("rgb16.png", true)),
      (Pixels{1.0f, 25700 / k, 1 / k, 1.0f, 32768 / k, 32769 / k, 0.0f, 1.0f}));
  EXPECT_EQ(pixels(read("rgba16.png", true)),
            (Pixels{1.0f, 25700 / k, 1 / k, 32768 / k, 100 / k, 200 / k,
                    300 / k, 1.0f}));
  EXPECT_EQ(
      pixels(read("grey16.png", true)),
      (Pixels{25701 / k, 25701 / k, 25701 / k, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}));
  // Not asked, or with no more than 8 bits, it is as it always was.
  EXPECT_EQ(read("rgb16.png", false).format(), PhPixelFormat::RGB8);
  EXPECT_EQ(read("rgb16.png", false).data()[1], 100);
}

// Two pixels, 200 and 100, whose opacity is a channel (255 and 50) or one of
// the greys (100 is seen through).
TEST(PhLightPictureTest, AGreyPngCanBeSeenThrough) {
  const std::vector<uint8_t> channel{
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
      0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
      0x08, 0x04, 0x00, 0x00, 0x00, 0x5E, 0x2B, 0xB7, 0x01, 0x00, 0x00, 0x00,
      0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x3E, 0xF1, 0x9F, 0x61,
      0x33, 0x00, 0x06, 0xE4, 0x02, 0x7E, 0x7D, 0x8E, 0x24, 0xE3, 0x00, 0x00,
      0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
  const std::vector<uint8_t> key{
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
      0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
      0x08, 0x00, 0x00, 0x00, 0x00, 0xD1, 0x49, 0x20, 0x56, 0x00, 0x00, 0x00,
      0x02, 0x74, 0x52, 0x4E, 0x53, 0x00, 0x64, 0x3C, 0x4C, 0x68, 0x79, 0x00,
      0x00, 0x00, 0x0B, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x3E, 0xC1,
      0x00, 0x00, 0x01, 0x9C, 0x00, 0xCC, 0x21, 0x5F, 0x52, 0x0F, 0x00, 0x00,
      0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
  const auto pixels = [](const std::vector<uint8_t> &png) {
    PhImage image;
    EXPECT_TRUE(PhDecodeImage(png.data(), png.size(), image, "png"));
    EXPECT_EQ(image.format(), PhPixelFormat::RGBA8);
    return image.isValid()
               ? std::vector<uint8_t>(image.data(),
                                      image.data() + image.totalBytes())
               : std::vector<uint8_t>();
  };
  EXPECT_EQ(pixels(channel),
            (std::vector<uint8_t>{200, 200, 200, 255, 100, 100, 100, 50}));
  EXPECT_EQ(pixels(key),
            (std::vector<uint8_t>{200, 200, 200, 255, 100, 100, 100, 0}));
}

// One pixel of infinity would be all of what is averaged with it.
TEST(PhLightPictureTest, EveryPixelIsANumber) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("sun.exr"), image));
  EXPECT_EQ(at(image, 0, 0), (std::array{65504.0f, 0.0f, -65504.0f, 1.0f}));
  EXPECT_EQ(at(image, 1, 0), (std::array{1.0f, 1.0f, 1.0f, 1.0f}));
}

TEST(PhLightPictureTest, ARadiancePictureHasItsLight) {
  PhImage image;
  ASSERT_TRUE(PhReadImage(dataFile("ramp.hdr"), image));
  expectLight(image, 24, 20);
  EXPECT_NEAR(at(image, 0, 0)[0], 60000.0f, 300.0f);
  for (int y = 0; y < 20; ++y)
    for (int x = y == 0 ? 1 : 0; x < 24; ++x) {
      const auto pixel = at(image, x, y);
      const auto wanted = ramp(x, y);
      // Eight bits with one exponent for the three.
      const float step =
          std::max({wanted[0], wanted[1], wanted[2]}) / 128.0f + 1e-6f;
      for (size_t c = 0; c < 3; ++c)
        ASSERT_NEAR(pixel[c], wanted[c], step) << x << ", " << y;
    }
  // Too narrow to be in runs.
  PhImage tiny;
  ASSERT_TRUE(PhReadImage(dataFile("tiny.hdr"), tiny));
  expectLight(tiny, 4, 4);
  EXPECT_NEAR(at(tiny, 3, 3)[1], 0.75f, 0.01f);
}

TEST(PhLightPictureTest, ARadiancePictureIsTheRightWayUp) {
  const auto read = [](const std::string &size, PhImage &image) {
    std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n" + size + "\n";
    // One, two; the pixel before once more; four.
    for (const std::string pixel : {std::string("\x80\x80\x80\x81", 4),
                                    std::string("\x80\x80\x80\x82", 4),
                                    std::string("\x01\x01\x01\x01", 4),
                                    std::string("\x80\x80\x80\x83", 4)})
      file += pixel;
    return PhDecodeImage(reinterpret_cast<const uint8_t *>(file.data()),
                         file.size(), image, ".HDR");
  };
  PhImage image;
  // A pixel said to be the one before cannot be a line's first.
  EXPECT_FALSE(read("-Y 2 +X 2", image));
  ASSERT_TRUE(read("-Y 1 +X 4", image));
  EXPECT_EQ(at(image, 0, 0)[0], 1.0f);
  EXPECT_EQ(at(image, 2, 0)[0], 2.0f);
  EXPECT_EQ(at(image, 3, 0)[0], 4.0f);
  ASSERT_TRUE(read("+Y 1 -X 4", image));
  EXPECT_EQ(at(image, 3, 0)[0], 1.0f);
  EXPECT_EQ(at(image, 0, 0)[0], 4.0f);
  EXPECT_FALSE(read("+X 4 -Y 1", image));
  EXPECT_FALSE(read("-Y 1 +X 5", image));
  EXPECT_FALSE(read("-Y 100000 +X 100000", image));
}

// Cut short anywhere, or with any byte changed, a file is read or it is not;
// nothing worse.
TEST(PhLightPictureTest, ADamagedFileIsNoneTheWorse) {
  for (const char *name : {"piz.exr", "tiled.exr", "dwaa.exr", "htj2k256.exr",
                           "window.exr", "ramp.hdr"}) {
    const PhByteArray whole = bytesOf(dataFile(name));
    for (size_t size = 0; size < whole.size(); size += 97) {
      PhImage image;
      PhDecodeImage(whole.data(), size, image);
    }
    uint32_t noise = 1;
    for (int i = 0; i < 300; ++i) {
      PhByteArray broken = whole;
      for (int k = 0; k < 3; ++k) {
        noise = noise * 1664525u + 1013904223u;
        broken[(noise >> 8) % broken.size()] = uint8_t(noise >> 3);
      }
      PhImage image;
      if (PhDecodeImage(broken.data(), broken.size(), image)) {
        EXPECT_TRUE(image.isValid());
      }
    }
  }
}

TEST(PhLightPictureTest, ForDisplayItIsTheSdrPicture) {
  PhImage image(2, 1, PhPixelFormat::RGBA16F);
  image.setColorSpace({.transfer = PhColorTransfer::Linear});
  const std::array<float, 8> light{
      0.5f,  0.0f,  -1.0f, 0.5f,
      40.0f, 20.0f, 0.0f,  std::numeric_limits<float>::quiet_NaN()};
  for (size_t i = 0; i < light.size(); ++i)
    reinterpret_cast<uint16_t *>(image.data())[i] = phFloatToHalf(light[i]);
  ASSERT_TRUE(PhImageOps::needsExpansion(image.format()));
  const auto sdr = PhImageOps::convert(image, PhPixelFormat::RGBA8);
  ASSERT_TRUE(sdr);
  EXPECT_EQ(sdr->colorSpace(), PhColorSpace{});
  const uint8_t *p = sdr->data();
  EXPECT_NEAR(p[0], 255.0f * std::pow(0.5f, 1.0f / 2.2f), 1.0f);
  EXPECT_EQ(p[1], 0);
  EXPECT_EQ(p[2], 0);
  EXPECT_EQ(p[3], 128);
  // Too bright to show: white at its brightest, its hue kept.
  EXPECT_EQ(p[4], 255);
  EXPECT_NEAR(p[5], 255.0f * std::pow(0.5f, 1.0f / 2.2f), 1.0f);
  EXPECT_EQ(p[7], 0);
  EXPECT_EQ(PhImageOps::convert(image, PhPixelFormat::RGB8)->channels(), 3);
}

// What draws a texture has the light; what reads its pixels, and the image
// nodes, a picture they can work on.
TEST(PhLightPictureTest, ATextureKeepsTheLightAndLendsAPicture) {
  PhImageTextureResource texture;
  texture.setSourcePath(dataFile("ramp.hdr"));
  texture.load();
  ASSERT_TRUE(texture.image());
  expectLight(*texture.image(), 24, 20);
  const auto lent = texture.acquireImage();
  ASSERT_TRUE(lent);
  EXPECT_EQ(lent->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(lent->width(), 24);
  EXPECT_EQ(texture.acquireImage(), lent); // made once

  PhImageLoadNode node;
  node.setPath(dataFile("zip.exr"));
  node.process();
  const auto loaded = node.outputs()[0]->value().getAs<PhImage>();
  ASSERT_TRUE(loaded);
  EXPECT_EQ(loaded->format(), PhPixelFormat::RGBA8);
}

TEST(PhLightPictureTest, ItsThumbnailIsAPicture) {
  PhImagePreviewProvider provider;
  const auto picture = provider.generate({}, dataFile("zip.exr"), 64);
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->format(), PhPixelFormat::RGBA8);
  PhByteArray png;
  EXPECT_TRUE(PhEncodeImage(*picture, "png", png));
}

TEST(PhLightPictureTest, SuchFilesAreImageTextures) {
  const std::string files = " " +
                            PhTypeRegistry::findType("ImageTextureResource")
                                ->meta(PhMeta::Extensions) +
                            " ";
  EXPECT_NE(files.find(" exr "), std::string::npos);
  EXPECT_NE(files.find(" hdr "), std::string::npos);
}

TEST(PhHalfTest, EveryHalfComesBackAsItself) {
  for (uint32_t half = 0; half < 0x10000; ++half) {
    if ((half & 0x7c00) == 0x7c00 && (half & 0x3ff))
      continue; // no number
    ASSERT_EQ(phFloatToHalf(phHalfToFloat(uint16_t(half))), half);
  }
  EXPECT_TRUE(std::isnan(phHalfToFloat(0x7e00)));
  EXPECT_EQ(phHalfToFloat(0x7bff), 65504.0f);
}
