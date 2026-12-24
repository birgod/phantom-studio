#include "codec/PhCodecs.hpp"
#include "PhWebpFile.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <webp/mux.h>

namespace {

using Bytes = std::vector<uint8_t>;

bool decode(const std::string &file, PhImageDecodeResult &out) {
  const auto *data = reinterpret_cast<const uint8_t *>(file.data());
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &each) {
    return each.canDecode(data, std::min<size_t>(file.size(), 16), nullptr);
  });
  return codec && std::string(codec->name()) == "webp" &&
         codec->decode(data, file.size(), out);
}

Bytes pixelsOf(const PhImageDecodeResult &image) {
  return {image.data.data(), image.data.data() + image.data.size()};
}

const Bytes kTwo = {255, 0, 0, 255, 0, 0, 255, 128};

TEST(PhWebpTest, WhatIsSeeThroughKeepsItsAlpha) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(webpFile(2, 1, kTwo), image));
  EXPECT_EQ(image.width, 2);
  EXPECT_EQ(image.height, 1);
  EXPECT_EQ(image.channels, 4);
  EXPECT_EQ(pixelsOf(image), kTwo);
}

TEST(PhWebpTest, WhatIsNotHasThreeChannels) {
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(webpFile(1, 2, {255, 0, 0, 255, 0, 255, 0, 255}), image));
  EXPECT_EQ(image.width, 1);
  EXPECT_EQ(image.height, 2);
  EXPECT_EQ(image.channels, 3);
  EXPECT_EQ(pixelsOf(image), (Bytes{255, 0, 0, 0, 255, 0}));
}

TEST(PhWebpTest, ALossyOneIsRead) {
  const Bytes grey(16 * 16 * 3, 128);
  uint8_t *made = nullptr;
  const size_t size = WebPEncodeRGB(grey.data(), 16, 16, 16 * 3, 90.0f, &made);
  const std::string file(reinterpret_cast<char *>(made), size);
  WebPFree(made);
  PhImageDecodeResult image;
  ASSERT_TRUE(decode(file, image));
  EXPECT_EQ(image.channels, 3);
  EXPECT_NEAR(image.data.data()[0], 128, 3);
}

TEST(PhWebpTest, OneThatMovesShowsItsFirstPicture) {
  WebPAnimEncoderOptions options;
  WebPAnimEncoderOptionsInit(&options);
  WebPAnimEncoder *encoder = WebPAnimEncoderNew(2, 1, &options);
  const Bytes pictures[] = {kTwo, {0, 255, 0, 255, 0, 255, 0, 255}};
  WebPConfig config;
  WebPConfigInit(&config);
  config.lossless = 1;
  int time = 0;
  for (const Bytes &pixels : pictures) {
    WebPPicture picture;
    WebPPictureInit(&picture);
    picture.use_argb = 1;
    picture.width = 2;
    picture.height = 1;
    WebPPictureImportRGBA(&picture, pixels.data(), 8);
    EXPECT_TRUE(WebPAnimEncoderAdd(encoder, &picture, time, &config));
    WebPPictureFree(&picture);
    time += 100;
  }
  EXPECT_TRUE(WebPAnimEncoderAdd(encoder, nullptr, time, nullptr));
  WebPData made;
  WebPDataInit(&made);
  EXPECT_TRUE(WebPAnimEncoderAssemble(encoder, &made));
  const std::string file(reinterpret_cast<const char *>(made.bytes), made.size);
  WebPDataClear(&made);
  WebPAnimEncoderDelete(encoder);

  PhImageDecodeResult image;
  ASSERT_TRUE(decode(file, image));
  EXPECT_EQ(image.width, 2);
  EXPECT_EQ(pixelsOf(image), kTwo);
}

TEST(PhWebpTest, WhatIsBrokenIsRefused) {
  const std::string file = webpFile(2, 1, kTwo);
  PhImageDecodeResult image;
  for (size_t size = 12; size + 1 < file.size(); ++size)
    EXPECT_FALSE(decode(file.substr(0, size), image)) << size;
  // A sound file of another kind that is also a RIFF.
  EXPECT_FALSE(decode(std::string("RIFF\x24\0\0\0WAVEfmt ", 16), image));
}

} // namespace
