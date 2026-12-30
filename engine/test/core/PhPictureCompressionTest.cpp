// Pictures of surfaces as an exported project has them: what their mipmaps are
// averaged as, what is lost in their blocks, and that they are read as they
// were written.

#include <codec/image/PhCookedPicture.hpp>
#include <codec/image/PhPictureCompression.hpp>
#include <core/PhBlockCompression.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <math/PhHalf.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::shared_ptr<PhImage> picture(int width, int height, PhPixelFormat format,
                                 const std::vector<uint8_t> &pixels) {
  auto made = std::make_shared<PhImage>(width, height, format);
  EXPECT_EQ(made->totalBytes(), pixels.size());
  std::memcpy(made->data(), pixels.data(),
              std::min(made->totalBytes(), pixels.size()));
  return made;
}

// Light and shade over colours that change more slowly, as things have them.
std::shared_ptr<PhImage> waves(int width, int height, PhPixelFormat format) {
  auto made = std::make_shared<PhImage>(width, height, format);
  const int channels = made->channels();
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const double shade = 0.6 + 0.4 * std::sin(x * 0.11 + y * 0.17);
      for (int c = 0; c < channels; ++c) {
        const double own = 0.7 + 0.3 * std::sin(x * 0.02 * (c + 1) + c);
        made->data()[(y * width + x) * channels + c] = static_cast<uint8_t>(
            std::lround(255.0 * own * (c < 3 ? shade : 1)));
      }
    }
  return made;
}

// Directions, as a normal map has them.
std::shared_ptr<PhImage> bumps(int width, int height) {
  auto made = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float nx = 0.6f * std::sin(x * 0.13f);
      const float ny = 0.6f * std::cos(y * 0.09f);
      const float nz = std::sqrt(1.0f - nx * nx - ny * ny);
      uint8_t *at = made->data() + (y * width + x) * 3;
      const float direction[] = {nx, ny, nz};
      for (int c = 0; c < 3; ++c)
        at[c] = static_cast<uint8_t>(
            std::lround((direction[c] * 0.5f + 0.5f) * 255.0f));
    }
  return made;
}

// How far off the values are on average, of the first `channels` of each pixel.
double error(const PhImage &one, const PhImage &other, int channels) {
  EXPECT_EQ(one.width(), other.width());
  EXPECT_EQ(one.height(), other.height());
  double sum = 0.0;
  const size_t count = static_cast<size_t>(one.width()) * one.height();
  for (size_t i = 0; i < count; ++i)
    for (int c = 0; c < channels; ++c) {
      const double off = double(one.data()[i * one.channels() + c]) -
                         double(other.data()[i * other.channels() + c]);
      sum += off * off;
    }
  return std::sqrt(sum / static_cast<double>(count * channels));
}

} // namespace

TEST(PhPictureCompression, AveragesAPictureAsWhatItIs) {
  // Half black, half white: as light, half as much; as numbers, their middle.
  const std::vector<uint8_t> halves{0,   0,   0,   255, 255, 255,
                                    255, 255, 255, 0,   0,   0};
  const auto chequered = picture(2, 2, PhPixelFormat::RGB8, halves);
  const auto color = phCompressPicture(chequered, PhPictureUse::Color);
  ASSERT_NE(color, nullptr);
  ASSERT_EQ(color->mipmaps().size(), 1u);
  EXPECT_EQ(color->mipmaps()[0]->width(), 1);
  EXPECT_NEAR(color->mipmaps()[0]->data()[0], 186, 1);
  const auto data = phCompressPicture(chequered, PhPictureUse::Data);
  EXPECT_NEAR(data->mipmaps()[0]->data()[0], 128, 1);

  // Two that lean apart face up between them, and as long as any direction.
  const auto leaning =
      picture(2, 1, PhPixelFormat::RGB8, {218, 128, 218, 37, 128, 218});
  const auto normal = phCompressPicture(leaning, PhPictureUse::Normal);
  const uint8_t *up = normal->mipmaps()[0]->data();
  EXPECT_NEAR(up[0], 128, 1);
  EXPECT_NEAR(up[1], 128, 1);
  EXPECT_NEAR(up[2], 255, 1);

  // What is not there does not colour what is.
  const auto cutout =
      picture(2, 1, PhPixelFormat::RGBA8, {255, 0, 0, 255, 0, 255, 0, 0});
  const auto cut = phCompressPicture(cutout, PhPictureUse::Color);
  const uint8_t *red = cut->mipmaps()[0]->data();
  EXPECT_EQ(red[0], 255);
  EXPECT_EQ(red[1], 0);
  EXPECT_NEAR(red[3], 128, 1);
}

TEST(PhPictureCompression, ACutoutIsThereAsMuchFromAfar) {
  // Thin leaves: one column in eight. And the other way round.
  for (const bool isMost : {false, true}) {
    std::vector<uint8_t> pixels;
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x) {
        const bool isThere = (x % 8 == 3) != isMost;
        for (const int value : {0, isThere ? 200 : 0, 0, isThere ? 255 : 0})
          pixels.push_back(static_cast<uint8_t>(value));
      }
    const auto cutout = picture(64, 64, PhPixelFormat::RGBA8, pixels);
    const auto partOf = [](const PhImage &level) {
      const int count = level.width() * level.height();
      int there = 0;
      for (int i = 0; i < count; ++i)
        there += level.data()[i * 4 + 3] >= 128;
      return static_cast<double>(there) / count;
    };
    const double part = partOf(*cutout);
    const auto plain = phMipmapsOf(*cutout, PhPictureUse::Color);
    const auto levels = phMipmapsOf(*cutout, PhPictureUse::Cutout);
    ASSERT_EQ(levels.size(), 6u);
    ASSERT_EQ(plain.size(), 6u);
    EXPECT_NEAR(partOf(*plain[3]), isMost ? 1.0 : 0.0, 1e-6)
        << "averaged alone all of it is, or nothing";
    // Down to where a column is as wide as a pixel, and never less.
    for (size_t i = 0; i < levels.size(); ++i) {
      EXPECT_GE(partOf(*levels[i]), part - 1e-6) << i;
      if (i < 1)
        EXPECT_LE(partOf(*levels[i]), part * 2.0 + 1e-6) << i;
      for (int at = 0; at < levels[i]->width(); ++at)
        if (levels[i]->data()[at * 4 + 3] >= 128)
          EXPECT_NEAR(levels[i]->data()[at * 4 + 1], 200, 1) << i;
    }
  }
  // One that is all there, or has no alpha, is averaged as any other.
  const auto same = [](const PhImage &of) {
    const auto one = phMipmapsOf(of, PhPictureUse::Color);
    const auto other = phMipmapsOf(of, PhPictureUse::Cutout);
    ASSERT_EQ(one.size(), other.size());
    for (size_t i = 0; i < one.size(); ++i)
      EXPECT_EQ(error(*one[i], *other[i], of.channels()), 0.0);
  };
  same(*waves(16, 16, PhPixelFormat::RGB8));
  same(*picture(4, 4, PhPixelFormat::RGBA8, std::vector<uint8_t>(64, 255)));

  EXPECT_EQ(phUseForBoth(PhPictureUse::Cutout, PhPictureUse::Color),
            PhPictureUse::Color);
  EXPECT_EQ(phUseForBoth(PhPictureUse::Cutout, PhPictureUse::Data),
            PhPictureUse::Data);
}

TEST(PhPictureCompression, GoesDownToOnePixelWhateverItsSides) {
  // The average stays, also where a side does not halve.
  const auto odd = waves(13, 5, PhPixelFormat::R8);
  const auto made = phCompressPicture(odd, PhPictureUse::Data);
  ASSERT_NE(made, nullptr);
  EXPECT_EQ(made->format(), PhPixelFormat::R8); // no blocks hold it
  std::vector<std::pair<int, int>> sizes;
  for (const auto &level : made->mipmaps())
    sizes.emplace_back(level->width(), level->height());
  EXPECT_EQ(sizes, (std::vector<std::pair<int, int>>{{6, 2}, {3, 1}, {1, 1}}));
  double sum = 0.0;
  for (size_t i = 0; i < odd->totalBytes(); ++i)
    sum += odd->data()[i];
  EXPECT_NEAR(made->mipmaps().back()->data()[0],
              sum / static_cast<double>(odd->totalBytes()), 2.0);
}

TEST(PhPictureCompression, LosesNextToNothing) {
  const auto check = [](const std::shared_ptr<PhImage> &original,
                        PhPictureUse use, PhPixelFormat blocks, int channels,
                        double most) {
    const auto made = phCompressPicture(original, use);
    ASSERT_NE(made, nullptr);
    EXPECT_EQ(made->format(), blocks);
    // 100x52 down to 1x1.
    ASSERT_EQ(made->mipmaps().size(), 6u);
    for (const auto &level : made->mipmaps())
      EXPECT_EQ(level->format(), blocks);
    PhImage read;
    ASSERT_TRUE(phDecompressBlockImage(*made, read));
    EXPECT_LT(error(*original, read, channels), most);
    ASSERT_EQ(read.mipmaps().size(), 6u);
    EXPECT_EQ(read.mipmaps()[1]->width(), 25);
    EXPECT_EQ(read.mipmaps()[1]->height(), 13);
  };
  check(waves(100, 52, PhPixelFormat::RGB8), PhPictureUse::Color,
        PhPixelFormat::BC7_RGBA, 3, 3.0);
  check(waves(100, 52, PhPixelFormat::RGBA8), PhPictureUse::Data,
        PhPixelFormat::BC7_RGBA, 4, 6.0);
  check(waves(100, 52, PhPixelFormat::R8), PhPictureUse::Data,
        PhPixelFormat::BC7_RGBA, 1, 2.0);
  check(bumps(100, 52), PhPictureUse::Normal, PhPixelFormat::BC5_RG, 2, 1.0);
}

TEST(PhPictureCompression, KeepsLight) {
  auto light = std::make_shared<PhImage>(64, 32, PhPixelFormat::RGBA16F);
  light->setColorSpace({.transfer = PhColorTransfer::Linear});
  auto *halves = reinterpret_cast<uint16_t *>(light->data());
  const auto valueAt = [](int x, int y, int c) {
    return std::exp2(x * 0.15f - 3.0f) * (0.5f + 0.4f * std::sin(y * 0.2f + c));
  };
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x)
      for (int c = 0; c < 4; ++c)
        halves[(y * 64 + x) * 4 + c] =
            phFloatToHalf(c < 3 ? valueAt(x, y, c) : 1.0f);
  const auto made = phCompressPicture(light, PhPictureUse::Color);
  ASSERT_NE(made, nullptr);
  EXPECT_EQ(made->format(), PhPixelFormat::BC6H_RGB);
  PhImage read;
  ASSERT_TRUE(phDecompressBlockImage(*made, read));
  ASSERT_EQ(read.format(), PhPixelFormat::RGBA16F);
  EXPECT_EQ(read.colorSpace(), light->colorSpace());
  const auto *found = reinterpret_cast<const uint16_t *>(read.data());
  // Everywhere in a block: an encoder that adds to memory it has not cleared
  // spoils the last rows only, by as much as they are. (Three colours that go
  // their own ways in one block are what these hold worst.)
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x)
      for (int c = 0; c < 3; ++c) {
        const float wanted = valueAt(x, y, c);
        ASSERT_NEAR(phHalfToFloat(found[(y * 64 + x) * 4 + c]), wanted,
                    wanted * 0.25f)
            << x << ' ' << y << ' ' << c;
      }
  // For whoever wants a picture to look at.
  const auto shown = PhImageOps::convert(*made, PhPixelFormat::RGB8);
  ASSERT_NE(shown, nullptr);
  EXPECT_EQ(shown->format(), PhPixelFormat::RGB8);

  // They hold no alpha.
  halves[3] = 0;
  EXPECT_EQ(phCompressPicture(light, PhPictureUse::Color)->format(),
            PhPixelFormat::RGBA16F);
}

TEST(PhPictureCompression, IsReadAsItWasWritten) {
  const auto made = phCompressPicture(waves(32, 16, PhPixelFormat::RGB8),
                                      PhPictureUse::Color);
  const auto bytes = phWriteCookedPicture(*made);
  ASSERT_TRUE(phIsCookedPicture(bytes.data(), bytes.size()));
  const auto read = phReadCookedPicture(bytes.data(), bytes.size());
  ASSERT_NE(read, nullptr);
  EXPECT_EQ(read->format(), made->format());
  EXPECT_EQ(read->width(), 32);
  EXPECT_EQ(std::memcmp(read->data(), made->data(), made->totalBytes()), 0);
  ASSERT_EQ(read->mipmaps().size(), made->mipmaps().size());
  for (size_t i = 0; i < made->mipmaps().size(); ++i)
    EXPECT_EQ(std::memcmp(read->mipmaps()[i]->data(),
                          made->mipmaps()[i]->data(),
                          made->mipmaps()[i]->totalBytes()),
              0);
  for (const size_t size : {size_t(0), size_t(20), bytes.size() - 1})
    EXPECT_EQ(phReadCookedPicture(bytes.data(), size), nullptr) << size;
  auto longer = bytes;
  longer.push_back(0);
  EXPECT_EQ(phReadCookedPicture(longer.data(), longer.size()), nullptr);
}
