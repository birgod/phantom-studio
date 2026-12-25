#include <asset/PhAssetTypeDesc.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <math/PhHalf.hpp>
#include "PhOpenImageIOCodec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>
#include <gtest/gtest.h>

namespace {

using Bytes = std::vector<uint8_t>;
using Pixel = std::array<int, 4>;

// Neither side under 32, below which OpenImageIO writes no JPEG 2000.
constexpr int kWidth = 48, kHeight = 36;

// Every place its own colour, so nothing turned or shifted goes unseen.
float colourAt(int x, int y, int channel) {
  switch (channel) {
  case 0:
    return float(x) / (kWidth - 1);
  case 1:
    return float(y) / (kHeight - 1);
  default:
    return 0.5f;
  }
}

// A file of `extension`'s format, written by OpenImageIO: `at` gives a channel
// of a pixel.
Bytes fileOf(const std::string &extension, OIIO::ImageSpec spec,
             const std::function<float(int, int, int)> &at) {
  std::vector<float> pixels;
  for (int y = 0; y < spec.height; ++y)
    for (int x = 0; x < spec.width; ++x)
      for (int c = 0; c < spec.nchannels; ++c)
        pixels.push_back(at(x, y, c));
  // Given floats, the writer turns a PPM upside down as it should a PFM only.
  if (extension == "ppm")
    spec.attribute("pnm:pfmflip", 0);
  Bytes file;
  OIIO::Filesystem::IOVecOutput sink(file);
  const std::string name = "picture." + extension;
  const auto out = OIIO::ImageOutput::create(name);
  if (!out || !out->set_ioproxy(&sink) || !out->open(name, spec) ||
      !out->write_image(OIIO::TypeFloat, pixels.data()) || out->has_error() ||
      !out->close()) {
    ADD_FAILURE() << "could not write a " << extension << ": "
                  << (out ? out->geterror() : OIIO::geterror());
    return {};
  }
  return file;
}

OIIO::ImageSpec specOf(int channels, OIIO::TypeDesc type = OIIO::TypeUInt8) {
  return OIIO::ImageSpec(kWidth, kHeight, channels, type);
}

// By the plugin's codec, whatever else there is.
bool decode(const Bytes &file, PhImageDecodeResult &out,
            const PhImageDecodeParams &params = {}) {
  return PhOpenImageIOCodec().decode(file.data(), file.size(), out, params);
}

Pixel pixelAt(const PhImageDecodeResult &image, int x, int y) {
  Pixel pixel{0, 0, 0, 255};
  const uint8_t *at =
      image.data.data() + (size_t(y) * image.width + x) * image.channels;
  for (int c = 0; c < 4; ++c)
    if (c < image.channels)
      pixel[c] = at[c];
  if (image.channels == 1)
    pixel[1] = pixel[2] = pixel[0];
  return pixel;
}

void expectNear(const Pixel &pixel, const Pixel &wanted, int off,
                const std::string &what) {
  for (int c = 0; c < 4; ++c)
    EXPECT_NEAR(pixel[c], wanted[c], off) << what << ", channel " << c;
}

float lightAt(const PhImageDecodeResult &image, int x, int y, int channel) {
  uint16_t half = 0;
  std::memcpy(&half,
              image.data.data() +
                  ((size_t(y) * image.width + x) * 4 + channel) * 2,
              sizeof(half));
  return phHalfToFloat(half);
}

int byteOf(float value) { return int(std::lround(value * 255.0f)); }

void big(Bytes &file, uint32_t value, int bytes) {
  for (int i = bytes - 1; i >= 0; --i)
    file.push_back(uint8_t(value >> (8 * i)));
}
void little(Bytes &file, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i)
    file.push_back(uint8_t(value >> (8 * i)));
}
void text(Bytes &file, std::string_view letters) {
  file.insert(file.end(), letters.begin(), letters.end());
}

// A Photoshop file of one flat picture: each channel's plane after the other.
Bytes psdOf(int mode, const std::vector<uint8_t> &colour, int width = 6,
            int height = 4) {
  Bytes file;
  text(file, "8BPS");
  big(file, 1, 2);
  big(file, 0, 4);
  big(file, 0, 2);
  big(file, uint32_t(colour.size()), 2);
  big(file, uint32_t(height), 4);
  big(file, uint32_t(width), 4);
  big(file, 8, 2);
  big(file, uint32_t(mode), 2);
  big(file, 0, 4); // palette
  big(file, 0, 4); // resources
  big(file, 0, 4); // layers
  big(file, 0, 2); // not compressed
  for (const uint8_t value : colour)
    file.insert(file.end(), size_t(width) * height, value);
  return file;
}

// 32 bits a pixel, blue first, from the bottom row up.
Bytes bmpOf(int width, int height, const std::array<uint8_t, 4> &bgrx) {
  Bytes file;
  const uint32_t size = uint32_t(width * height * 4);
  text(file, "BM");
  little(file, 54 + size, 4);
  little(file, 0, 4);
  little(file, 54, 4);
  little(file, 40, 4);
  little(file, uint32_t(width), 4);
  little(file, uint32_t(height), 4);
  little(file, 1, 2);
  little(file, 32, 2);
  little(file, 0, 4);
  little(file, size, 4);
  little(file, 2835, 4);
  little(file, 2835, 4);
  little(file, 0, 4);
  little(file, 0, 4);
  for (int i = 0; i < width * height; ++i)
    file.insert(file.end(), bgrx.begin(), bgrx.end());
  return file;
}

// Two rows of two, red over blue, stored from the bottom up (a TGA's habit)
// or from the top down.
Bytes tgaOf(bool topDown) {
  Bytes file = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  little(file, 2, 2);
  little(file, 2, 2);
  file.push_back(24);
  file.push_back(topDown ? 0x20 : 0);
  const std::array<uint8_t, 3> red{0, 0, 255}, blue{255, 0, 0};
  for (const auto &row :
       topDown ? std::array{red, blue} : std::array{blue, red})
    for (int x = 0; x < 2; ++x)
      file.insert(file.end(), row.begin(), row.end());
  return file;
}

Bytes ddsHead(int width, int height) {
  Bytes file;
  text(file, "DDS ");
  little(file, 124, 4);
  little(file, 0x1007, 4); // caps, height, width, pixel format
  little(file, uint32_t(height), 4);
  little(file, uint32_t(width), 4);
  for (int i = 0; i < 14; ++i)
    little(file, 0, 4);
  return file;
}

// One block of BC1, all of one colour (565).
Bytes ddsOf(uint16_t colour) {
  Bytes file = ddsHead(4, 4);
  little(file, 32, 4);
  little(file, 4, 4); // by its four letters
  text(file, "DXT1");
  for (int i = 0; i < 5; ++i)
    little(file, 0, 4);
  little(file, 0x1000, 4);
  for (int i = 0; i < 4; ++i)
    little(file, 0, 4);
  little(file, colour, 2);
  little(file, 0, 2);
  little(file, 0, 4);
  return file;
}

// One file of each format there is a test file for, all of them whole.
std::vector<std::pair<std::string, Bytes>> oneOfEach() {
  std::vector<std::pair<std::string, Bytes>> files;
  for (const char *extension :
       {"tif", "tga", "bmp", "webp", "gif", "jp2", "j2k", "ppm", "sgi"})
    files.emplace_back(extension, fileOf(extension, specOf(3), colourAt));
  files.emplace_back("pfm",
                     fileOf("pfm", specOf(3, OIIO::TypeFloat), colourAt));
  files.emplace_back("psd", psdOf(3, {200, 100, 50}));
  files.emplace_back("dds", ddsOf(0xf800));
  return files;
}

} // namespace

TEST(PhOpenImageIOCodecTest, EveryFormatComesAsItWasDrawn) {
  // Those that keep every colour, and those that only come near.
  const std::pair<const char *, int> formats[] = {
      {"tif", 1}, {"tga", 1}, {"bmp", 1},   {"jp2", 2}, {"j2k", 2},
      {"ppm", 1}, {"sgi", 1}, {"webp", 12}, {"gif", 24}};
  for (const auto &[extension, off] : formats) {
    PhImageDecodeResult image;
    ASSERT_TRUE(decode(fileOf(extension, specOf(3), colourAt), image))
        << extension;
    ASSERT_EQ(image.width, kWidth) << extension;
    ASSERT_EQ(image.height, kHeight) << extension;
    EXPECT_EQ(image.format, PhPixelFormat::Unknown) << extension;
    for (const auto &[x, y] : {std::pair{0, 0},
                               {kWidth - 1, 0},
                               {0, kHeight - 1},
                               {kWidth - 1, kHeight - 1}})
      expectNear(
          pixelAt(image, x, y),
          {byteOf(colourAt(x, y, 0)), byteOf(colourAt(x, y, 1)), 128, 255}, off,
          std::string(extension) + " at " + std::to_string(x) + "," +
              std::to_string(y));
  }
}

// The engine takes colour that is not scaled by the alpha beside it. Files hold
// either, and say which.
TEST(PhOpenImageIOCodecTest, ColourIsNotScaledByTheAlpha) {
  const float straight[] = {0.8f, 0.4f, 0.2f, 0.5f};
  for (const char *extension : {"tif", "tga", "webp", "bmp", "sgi"}) {
    OIIO::ImageSpec spec = specOf(4);
    spec.attribute("oiio:UnassociatedAlpha", 1);
    spec.attribute("Compression", "lossless");
    if (std::string_view(extension) != "webp")
      spec.erase_attribute("Compression");
    PhImageDecodeResult image;
    ASSERT_TRUE(decode(
        fileOf(extension, spec, [&](int, int, int c) { return straight[c]; }),
        image))
        << extension;
    ASSERT_EQ(image.channels, 4) << extension;
    expectNear(pixelAt(image, 5, 5), {204, 102, 51, 128}, 2, extension);
  }
  // Scaled in the file.
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(fileOf("tif", specOf(4),
                            [&](int, int, int c) {
                              return c == 3 ? 0.5f : straight[c] * 0.5f;
                            }),
                     image));
  ASSERT_EQ(image.channels, 4);
  expectNear(pixelAt(image, 5, 5), {204, 102, 51, 128}, 2, "scaled tif");
}

TEST(PhOpenImageIOCodecTest, GreyStaysGrey) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(fileOf("tif", specOf(1), colourAt), image));
  EXPECT_EQ(image.channels, 1);
  expectNear(pixelAt(image, kWidth - 1, 0), {255, 255, 255, 255}, 0, "grey");

  OIIO::ImageSpec spec = specOf(2);
  spec.channelnames = {"Y", "A"};
  spec.alpha_channel = 1;
  spec.attribute("oiio:UnassociatedAlpha", 1);
  PhImageDecodeResult seeThrough;
  ASSERT_TRUE(decode(
      fileOf("tif", spec, [](int, int, int c) { return c ? 0.5f : 0.8f; }),
      seeThrough));
  ASSERT_EQ(seeThrough.channels, 4);
  expectNear(pixelAt(seeThrough, 3, 3), {204, 204, 204, 128}, 1, "grey, alpha");
}

TEST(PhOpenImageIOCodecTest, SixteenBitsBecomeEight) {
  PhImageDecodeResult image;
  ASSERT_TRUE(
      decode(fileOf("tif", specOf(3, OIIO::TypeUInt16), colourAt), image));
  EXPECT_EQ(image.format, PhPixelFormat::Unknown);
  EXPECT_EQ(image.channels, 3);
  expectNear(pixelAt(image, kWidth - 1, kHeight - 1), {255, 255, 128, 255}, 1,
             "16 bits");
}

// Asked for as stored, as a log picture is, no bit is lost.
TEST(PhOpenImageIOCodecTest, AsStoredFineNumbersKeepTheirBits) {
  const PhImageDecodeParams asStored{{"asStored", PhVariant(true)}};
  const auto fine = [](int x, int, int c) {
    return (c == 3 ? 32768 : 30000 + x * (c + 1)) / 65535.0f;
  };
  OIIO::ImageSpec straight = specOf(4, OIIO::TypeUInt16);
  straight.attribute("oiio:UnassociatedAlpha", 1);
  for (const auto &[what, spec] :
       {std::pair{"three channels", specOf(3, OIIO::TypeUInt16)},
        std::pair{"straight alpha", straight},
        std::pair{"scaled by its alpha", specOf(4, OIIO::TypeUInt16)}}) {
    PhImageDecodeResult image;
    ASSERT_TRUE(decode(fileOf("tif", spec, fine), image, asStored)) << what;
    ASSERT_EQ(image.format, PhPixelFormat::RGBA32F) << what;
    ASSERT_EQ(image.data.size(), size_t(kWidth) * kHeight * 16) << what;
    const bool scaled = std::string_view(what) == "scaled by its alpha";
    for (const int x : {0, 1, 20}) {
      float pixel[4];
      std::memcpy(pixel, image.data.data() + size_t(kWidth + x) * 16, 16);
      for (int c = 0; c < 3; ++c)
        EXPECT_NEAR(pixel[c] * (scaled ? 32768 / 65535.0f : 1.0f),
                    fine(x, 1, c), 2e-6f)
            << what << " at " << x << ", channel " << c;
      EXPECT_NEAR(pixel[3], spec.nchannels == 4 ? 32768 / 65535.0f : 1.0f,
                  2e-6f)
          << what;
    }
  }
  // 8 bits are all there is of these.
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(fileOf("tif", specOf(3), colourAt), image, asStored));
  EXPECT_EQ(image.channels, 3);
  EXPECT_EQ(image.format, PhPixelFormat::Unknown);
}

// Floats are light, brighter than white included, as an EXR's are.
TEST(PhOpenImageIOCodecTest, FloatsAreLinearLight) {
  for (const char *extension : {"tif", "pfm"}) {
    PhImageDecodeResult image;
    ASSERT_TRUE(decode(fileOf(extension, specOf(3, OIIO::TypeFloat),
                              [](int x, int y, int c) {
                                return c == 0   ? 12.0f
                                       : c == 1 ? colourAt(x, y, 1)
                                                : 1e9f;
                              }),
                       image))
        << extension;
    ASSERT_EQ(image.format, PhPixelFormat::RGBA16F) << extension;
    EXPECT_EQ(image.colorSpace.transfer, PhColorTransfer::Linear);
    EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 0), 12.0f) << extension;
    EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 1), 0.0f) << extension;
    EXPECT_FLOAT_EQ(lightAt(image, 0, kHeight - 1, 1), 1.0f) << extension;
    // More than a half holds: the brightest it does, not infinity.
    EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 2), 65504.0f) << extension;
    EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 3), 1.0f) << extension;
  }

  // Scaled by its alpha in the file.
  PhImageDecodeResult image;
  ASSERT_TRUE(
      decode(fileOf("tif", specOf(4, OIIO::TypeFloat),
                    [](int, int, int c) { return c == 3 ? 0.5f : 2.0f; }),
             image));
  EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 0), 4.0f);
  EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 3), 0.5f);
}

TEST(PhOpenImageIOCodecTest, ReadsPhotoshopFiles) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(psdOf(3, {200, 100, 50}), image));
  EXPECT_EQ(image.width, 6);
  EXPECT_EQ(image.height, 4);
  expectNear(pixelAt(image, 5, 3), {200, 100, 50, 255}, 1, "psd");
}

// Ink kept as Photoshop does, 255 being none.
TEST(PhOpenImageIOCodecTest, InkBecomesColour) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(psdOf(4, {255, 0, 255, 255}), image));
  ASSERT_GE(image.channels, 3);
  expectNear(pixelAt(image, 2, 2), {255, 0, 255, 255}, 2, "magenta, psd");

  OIIO::ImageSpec spec = specOf(4);
  spec.channelnames = {"C", "M", "Y", "K"};
  spec.alpha_channel = -1;
  spec.attribute("tiff:ColorSpace", "CMYK");
  PhImageDecodeResult tiff;
  ASSERT_TRUE(decode(
      fileOf("tif", spec, [](int, int, int c) { return c == 1 ? 1.0f : 0.0f; }),
      tiff));
  EXPECT_EQ(tiff.channels, 3);
  expectNear(pixelAt(tiff, 2, 2), {255, 0, 255, 255}, 2, "magenta, tif");
}

TEST(PhOpenImageIOCodecTest, ReadsDdsBlocks) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(ddsOf(0xf800), image));
  EXPECT_EQ(image.width, 4);
  expectNear(pixelAt(image, 3, 3), {255, 0, 0, 255}, 1, "dds");
}

// The fourth byte of a pixel is an alpha only in a BMP that uses it.
TEST(PhOpenImageIOCodecTest, ABmpWithItsFourthByteUnusedIsSeen) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(bmpOf(3, 2, {50, 100, 200, 0}), image));
  EXPECT_EQ(image.channels, 3);
  expectNear(pixelAt(image, 1, 1), {200, 100, 50, 255}, 0, "unused");
  PhImageDecodeResult used;
  ASSERT_TRUE(decode(bmpOf(3, 2, {50, 100, 200, 90}), used));
  expectNear(pixelAt(used, 1, 1), {200, 100, 50, 90}, 0, "used");
}

TEST(PhOpenImageIOCodecTest, ATgaIsTheRightWayUp) {
  for (const bool topDown : {false, true}) {
    PhImageDecodeResult image;
    ASSERT_TRUE(decode(tgaOf(topDown), image)) << topDown;
    expectNear(pixelAt(image, 0, 0), {255, 0, 0, 255}, 0, "top");
    expectNear(pixelAt(image, 0, 1), {0, 0, 255, 255}, 0, "bottom");
  }
}

// Red over blue, by hand: a PPM from the top down, a PFM from the bottom up.
TEST(PhOpenImageIOCodecTest, APpmAndAPfmAreTheRightWayUp) {
  Bytes ppm;
  text(ppm, "P3\n1 2\n255\n255 0 0\n0 0 255\n");
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(ppm, image));
  expectNear(pixelAt(image, 0, 0), {255, 0, 0, 255}, 0, "top");
  expectNear(pixelAt(image, 0, 1), {0, 0, 255, 255}, 0, "bottom");

  Bytes pfm;
  text(pfm, "PF\n1 2\n-1.0\n");
  for (const uint32_t bits : {0u, 0u, 0x3f800000u, 0x3f800000u, 0u, 0u})
    little(pfm, bits, 4);
  PhImageDecodeResult light;
  ASSERT_TRUE(decode(pfm, light));
  EXPECT_FLOAT_EQ(lightAt(light, 0, 0, 0), 1.0f);
  EXPECT_FLOAT_EQ(lightAt(light, 0, 0, 2), 0.0f);
  EXPECT_FLOAT_EQ(lightAt(light, 0, 1, 2), 1.0f);
}

// As the JPEG codec turns a phone's photo, and with the same way to not.
TEST(PhOpenImageIOCodecTest, IsTurnedAsItsOrientationSays) {
  for (const auto type : {OIIO::TypeUInt8, OIIO::TypeFloat}) {
    OIIO::ImageSpec spec = specOf(3, type);
    spec.attribute("Orientation", 6); // a quarter clockwise to be seen
    const Bytes file = fileOf("tif", spec, colourAt);
    PhImageDecodeResult image;
    ASSERT_TRUE(decode(file, image));
    EXPECT_EQ(image.width, kHeight);
    EXPECT_EQ(image.height, kWidth);
    // What was at the bottom left is at the top left.
    if (type == OIIO::TypeUInt8)
      expectNear(pixelAt(image, 0, 0), {0, 255, 128, 255}, 1, "turned");
    else
      EXPECT_FLOAT_EQ(lightAt(image, 0, 0, 1), 1.0f);

    PhImageDecodeResult stored;
    ASSERT_TRUE(decode(file, stored, {{"exifOrientation", PhVariant(false)}}));
    EXPECT_EQ(stored.width, kWidth);
  }
}

// A file cut short anywhere is refused or read as far as it goes, and what is
// said of its size holds.
TEST(PhOpenImageIOCodecTest, DamagedFilesDoNoHarm) {
  for (const auto &[extension, whole] : oneOfEach()) {
    ASSERT_FALSE(whole.empty()) << extension;
    PhImageDecodeResult image;
    EXPECT_TRUE(decode(whole, image)) << extension;
    for (int part = 0; part < 40; ++part) {
      const Bytes cut(whole.begin(), whole.begin() + whole.size() * part / 40);
      PhImageDecodeResult got;
      if (decode(cut, got)) {
        EXPECT_GE(got.data.size(),
                  size_t(got.width) * got.height * got.channels)
            << extension;
      }
    }
    // Every byte of its head wrong in turn.
    for (size_t at = 0; at < std::min<size_t>(whole.size(), 96); ++at) {
      Bytes wrong = whole;
      wrong[at] ^= 0xff;
      PhImageDecodeResult got;
      decode(wrong, got);
    }
  }
  PhImageDecodeResult got;
  EXPECT_FALSE(decode(Bytes(500, 0x42), got));
  EXPECT_FALSE(decode({}, got));
}

// The engine's own formats stay with the engine's codecs, whatever they are
// called; the others are found by their first bytes or their extension.
TEST(PhOpenImageIOCodecTest, TakesOnlyWhatTheEngineDoesNot) {
  const auto codecFor = [](const Bytes &header, const char *extension) {
    const auto *codec =
        PhImageCodecs().findIf([&](const PhImageCodecInterface &each) {
          return each.canDecode(header.data(),
                                std::min<size_t>(header.size(), 16), extension);
        });
    return std::string(codec ? codec->name() : "none");
  };
  EXPECT_EQ(codecFor({}, "png"), "png");
  EXPECT_EQ(codecFor({}, "jpg"), "jpeg");
  EXPECT_EQ(codecFor({}, "gif"), "gif");
  EXPECT_EQ(codecFor({}, "webp"), "webp");
  EXPECT_EQ(codecFor({}, "exr"), "exr");
  EXPECT_EQ(codecFor({}, "hdr"), "radiance");
  EXPECT_EQ(codecFor({0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'}, "tif"),
            "png");
  EXPECT_EQ(codecFor({}, "tga"), "openimageio");
  EXPECT_EQ(codecFor({}, "TIF"), "openimageio");
  for (const auto &[extension, file] : oneOfEach()) {
    if (extension == "tga") // which has nothing to be known by
      continue;
    const bool isOfTheEngine = extension == "gif" || extension == "webp";
    EXPECT_EQ(codecFor(file, nullptr),
              isOfTheEngine ? extension : "openimageio")
        << extension;
  }
  EXPECT_EQ(codecFor({'h', 'e', 'l', 'l', 'o'}, "txt"), "none");
}

// With the plugin there, its formats are image textures and in the dialogs.
TEST(PhOpenImageIOCodecTest, ItsFormatsAreImageTextures) {
  for (const std::string &extension : PhOpenImageIOCodec().extensions())
    EXPECT_EQ(PhAssetTypes::typeForExtension(extension), "ImageTextureResource")
        << extension;
  const std::string patterns =
      " " + PhCodecPatterns("ImageCodecInterface") + " ";
  EXPECT_NE(patterns.find(" *.psd "), std::string::npos) << patterns;

  PhImage image;
  const Bytes file = fileOf("tga", specOf(3), colourAt);
  EXPECT_TRUE(PhDecodeImage(file.data(), file.size(), image, ".tga"));
  EXPECT_EQ(image.format(), PhPixelFormat::RGB8);
}
