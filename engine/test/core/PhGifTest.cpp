#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/image/impl/PhGifReader.hpp"
#include "core/PhImage.hpp"
#include "media/PhMediaDecoder.hpp"
#include "resource/media/PhMovieResource.hpp"
#include "PhTestDirectories.hpp"

#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {
using Bytes = std::vector<uint8_t>;

constexpr int kStays = 1, kGoes = 2, kGivesBack = 3;

// Writes a GIF of four colours: red, green, blue, and one that is see-through.
class Gif {
public:
  Gif(int width, int height) {
    for (const char c : std::string_view("GIF89a"))
      _file.push_back(static_cast<uint8_t>(c));
    words({width, height});
    _file.insert(_file.end(), {0x81, 0, 0});
    _file.insert(_file.end(), {255, 0, 0, 0, 255, 0, 0, 0, 255, 9, 9, 9});
  }

  // `pixels` as "rgb.", row after row; `delay` in hundredths of a second.
  Gif &add(int x, int y, int width, int height, int delay, int after,
           std::string_view pixels) {
    _file.insert(_file.end(),
                 {0x21, 0xf9, 4, static_cast<uint8_t>(after << 2 | 1)});
    words({delay});
    _file.insert(_file.end(), {3, 0, 0x2c});
    words({x, y, width, height});
    _file.insert(_file.end(), {0, 2});
    // Cleared before every pixel, codes stay three bits long.
    uint32_t bits = 0;
    int held = 0;
    Bytes data;
    const auto put = [&](uint32_t code) {
      bits |= code << held;
      for (held += 3; held >= 8; held -= 8, bits >>= 8)
        data.push_back(static_cast<uint8_t>(bits));
    };
    for (const char pixel : pixels) {
      put(4);
      put(static_cast<uint32_t>(std::string_view("rgb.").find(pixel)));
    }
    put(5);
    data.push_back(static_cast<uint8_t>(bits));
    _file.push_back(static_cast<uint8_t>(data.size()));
    _file.insert(_file.end(), data.begin(), data.end());
    _file.push_back(0);
    return *this;
  }

  Bytes done() const {
    Bytes file = _file;
    file.push_back(0x3b);
    return file;
  }

private:
  void words(std::initializer_list<int> values) {
    for (const int value : values) {
      _file.push_back(static_cast<uint8_t>(value));
      _file.push_back(static_cast<uint8_t>(value >> 8));
    }
  }

  Bytes _file;
};

// Pixels in the letters Gif takes, a dot for each that is see-through.
std::string lettersOf(const uint8_t *rgba, int count) {
  std::string letters;
  for (int i = 0; i < count; ++i, rgba += 4)
    letters += rgba[3] == 0     ? '.'
               : rgba[0] == 255 ? 'r'
               : rgba[1] == 255 ? 'g'
               : rgba[2] == 255 ? 'b'
                                : '?';
  return letters;
}

std::string next(PhGifReader &gif, double *start = nullptr) {
  Bytes rgba(static_cast<size_t>(gif.width()) * gif.height() * 4);
  return gif.read(rgba.data(), start)
             ? lettersOf(rgba.data(), gif.width() * gif.height())
             : "none";
}

Bytes threePictures() {
  return Gif(3, 1)
      .add(0, 0, 3, 1, 10, kStays, "rrr")
      .add(1, 0, 1, 1, 50, kStays, "g")
      .add(2, 0, 1, 1, 20, kStays, "b")
      .done();
}

std::string written(std::string_view name, const Bytes &file) {
  const auto path = phTestFile(name);
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(file.data()),
             static_cast<std::streamsize>(file.size()));
  return path.string();
}

// 20 by 20, compressed and interlaced as an ordinary program does it: the
// colour of a pixel is (x * y / 3 + x) % 16 of a palette of sixteen.
const Bytes kInterlaced{
    0x47, 0x49, 0x46, 0x38, 0x37, 0x61, 0x14, 0x00, 0x14, 0x00, 0x83, 0x00,
    0x00, 0x00, 0xff, 0x00, 0x10, 0xef, 0x07, 0x20, 0xdf, 0x0e, 0x30, 0xcf,
    0x15, 0x40, 0xbf, 0x1c, 0x50, 0xaf, 0x23, 0x60, 0x9f, 0x2a, 0x70, 0x8f,
    0x31, 0x80, 0x7f, 0x38, 0x90, 0x6f, 0x3f, 0xa0, 0x5f, 0x46, 0xb0, 0x4f,
    0x4d, 0xc0, 0x3f, 0x54, 0xd0, 0x2f, 0x5b, 0xe0, 0x1f, 0x62, 0xf0, 0x0f,
    0x69, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00, 0x14, 0x00, 0x40, 0x08,
    0xff, 0x00, 0x01, 0x04, 0x10, 0x30, 0x80, 0x40, 0x01, 0x03, 0x07, 0x10,
    0x24, 0x50, 0xb0, 0x80, 0x41, 0x03, 0x07, 0x0f, 0x04, 0x12, 0x04, 0x30,
    0xe0, 0xc0, 0x02, 0x07, 0x02, 0x0c, 0x24, 0x68, 0x10, 0x80, 0x00, 0x02,
    0x06, 0x0f, 0x2a, 0x2a, 0xc0, 0x58, 0x00, 0x80, 0x01, 0x06, 0x03, 0x12,
    0x3c, 0x38, 0x29, 0x40, 0x65, 0x01, 0x06, 0x02, 0x10, 0x3c, 0x28, 0xb0,
    0x20, 0x26, 0x00, 0x01, 0x04, 0x0e, 0x24, 0xb8, 0x78, 0xb3, 0x80, 0x4e,
    0x06, 0x0e, 0x28, 0xfa, 0x54, 0xc0, 0x00, 0x40, 0x01, 0x05, 0x0f, 0x08,
    0x24, 0x70, 0x30, 0x00, 0x41, 0x03, 0x01, 0x07, 0x18, 0x04, 0x30, 0xb0,
    0xc0, 0x28, 0x52, 0x81, 0x03, 0x0e, 0x22, 0x60, 0xd8, 0x20, 0x22, 0x4e,
    0x9f, 0x0b, 0x81, 0x46, 0x1c, 0xa0, 0x11, 0xa4, 0x80, 0x02, 0x08, 0x2e,
    0x76, 0x3c, 0xa0, 0xa0, 0x01, 0x45, 0x8d, 0x00, 0x3c, 0x72, 0x3c, 0x8a,
    0xd1, 0x62, 0xd2, 0x8f, 0x01, 0x0a, 0x2c, 0x15, 0x60, 0x74, 0xc1, 0x54,
    0x98, 0x07, 0x1a, 0x34, 0x75, 0xa0, 0x74, 0xa6, 0x02, 0x93, 0x55, 0x0f,
    0x38, 0x78, 0x39, 0x40, 0x41, 0x00, 0x99, 0x06, 0x1a, 0x10, 0xa8, 0x99,
    0x00, 0x80, 0xe2, 0x92, 0x03, 0x0d, 0x1a, 0x50, 0x48, 0xf4, 0xa1, 0x44,
    0xcd, 0x0a, 0x6f, 0x12, 0xd8, 0x4c, 0x34, 0x28, 0x4e, 0xd2, 0x40, 0x45,
    0x1b, 0xe8, 0xb9, 0xd5, 0xed, 0xd9, 0xd6, 0xac, 0xdb, 0xde, 0x7c, 0x2b,
    0x3b, 0xe7, 0xc8, 0x8e, 0x69, 0x49, 0x7e, 0x8c, 0xe8, 0xb1, 0x68, 0xef,
    0xb8, 0x1f, 0x81, 0xfb, 0x0e, 0xae, 0xb4, 0x6e, 0x51, 0xba, 0x4d, 0xa5,
    0x1a, 0x40, 0xea, 0xd1, 0xaa, 0xf3, 0xa3, 0xcf, 0x0f, 0x43, 0x2f, 0xc9,
    0x12, 0x01, 0xe1, 0xc3, 0xd5, 0xaf, 0x9b, 0x84, 0x69, 0x52, 0xb2, 0x63,
    0xeb, 0x2f, 0x5b, 0x76, 0x11, 0x27, 0xf0, 0x3d, 0xa8, 0xe2, 0xc8, 0x04,
    0x50, 0x2a, 0x10, 0x0f, 0x79, 0x31, 0x83, 0xc9, 0x01, 0x01, 0x00, 0x3b};
} // namespace

TEST(PhGifTest, APictureIsDrawnOverTheOnesBefore) {
  PhGifReader gif;
  ASSERT_TRUE(gif.open(Gif(4, 1)
                           .add(0, 0, 4, 1, 5, kStays, "rrr.")
                           .add(1, 0, 2, 1, 5, kGoes, "g.")
                           .add(3, 0, 1, 1, 5, kGivesBack, "b")
                           .add(0, 0, 1, 1, 5, kStays, "b")
                           .done()));
  EXPECT_EQ(gif.pictureCount(), 4);
  EXPECT_EQ(next(gif), "rrr.");
  EXPECT_EQ(next(gif), "rgr.") << "see-through leaves what is there";
  EXPECT_EQ(next(gif), "r..b") << "all of the one before went";
  EXPECT_EQ(next(gif), "b...") << "what was under the one before is back";
  EXPECT_EQ(next(gif), "none");
}

TEST(PhGifTest, EachPictureHasATimeOfItsOwn) {
  PhGifReader gif;
  ASSERT_TRUE(gif.open(Gif(1, 1)
                           .add(0, 0, 1, 1, 50, kStays, "r")
                           .add(0, 0, 1, 1, 0, kStays, "g")
                           .add(0, 0, 1, 1, 7, kStays, "b")
                           .done()));
  double start = -1.0;
  EXPECT_EQ(next(gif, &start), "r");
  EXPECT_DOUBLE_EQ(start, 0.0);
  EXPECT_EQ(next(gif, &start), "g");
  EXPECT_DOUBLE_EQ(start, 0.5);
  EXPECT_EQ(next(gif, &start), "b");
  EXPECT_DOUBLE_EQ(start, 0.6) << "none is a tenth of a second";
  EXPECT_DOUBLE_EQ(gif.duration(), 0.67);
}

TEST(PhGifTest, SeekingFindsThePictureThatIsSeenThen) {
  PhGifReader gif;
  ASSERT_TRUE(gif.open(threePictures()));
  EXPECT_DOUBLE_EQ(gif.seek(0.59), 0.1);
  EXPECT_EQ(next(gif), "rgr");
  EXPECT_DOUBLE_EQ(gif.seek(0.6), 0.6);
  EXPECT_EQ(next(gif), "rgb");
  EXPECT_DOUBLE_EQ(gif.seek(0.6), 0.6);
  EXPECT_EQ(next(gif), "rgb") << "the same once more";
  EXPECT_DOUBLE_EQ(gif.seek(0.0), 0.0);
  EXPECT_EQ(next(gif), "rrr") << "back, with nothing of the later ones";
  EXPECT_DOUBLE_EQ(gif.seek(99.0), 0.6);
  EXPECT_EQ(next(gif), "rgb") << "past the end, the last";
}

TEST(PhGifTest, PicturesMayReachOutOfTheWhole) {
  PhGifReader gif;
  ASSERT_TRUE(gif.open(Gif(2, 2)
                           .add(1, 1, 2, 2, 5, kGoes, "rggb")
                           .add(5, 0, 1, 1, 5, kGoes, "r")
                           .add(0, 5, 1, 1, 5, kGoes, "r")
                           .done()));
  EXPECT_EQ(next(gif), "...r");
  EXPECT_EQ(next(gif), "....");
  EXPECT_EQ(next(gif), "....");
}

// Scaled up, a black that nobody sees would darken the edge.
TEST(PhGifTest, WhatIsSeeThroughTakesTheColourBesideIt) {
  PhGifReader gif;
  ASSERT_TRUE(gif.open(Gif(3, 1).add(0, 0, 3, 1, 5, kStays, "g..").done()));
  Bytes rgba(12);
  ASSERT_TRUE(gif.read(rgba.data()));
  EXPECT_EQ(rgba, (Bytes{0, 255, 0, 255, 0, 255, 0, 0, 0, 0, 0, 0}));
}

TEST(PhGifTest, CompressedAndInterlaced) {
  PhImage image;
  ASSERT_TRUE(PhDecodeImage(kInterlaced.data(), kInterlaced.size(), image));
  ASSERT_EQ(image.width(), 20);
  ASSERT_EQ(image.height(), 20);
  ASSERT_EQ(image.format(), PhPixelFormat::RGBA8);
  for (int y = 0; y < 20; ++y) {
    for (int x = 0; x < 20; ++x) {
      const int color = (x * y / 3 + x) % 16;
      const uint8_t *pixel =
          image.data() + static_cast<ptrdiff_t>(y * 20 + x) * 4;
      ASSERT_EQ(pixel[0], color * 16) << x << "," << y;
      ASSERT_EQ(pixel[1], 255 - color * 16) << x << "," << y;
      ASSERT_EQ(pixel[2], color * 7) << x << "," << y;
      ASSERT_EQ(pixel[3], 255) << x << "," << y;
    }
  }
}

// Cut off anywhere, or with any byte wrong, it gives what it can and no more.
TEST(PhGifTest, WhatIsBrokenDoesNoHarm) {
  for (const Bytes &whole : {threePictures(), kInterlaced}) {
    const auto readAll = [](Bytes file) {
      PhGifReader gif;
      if (!gif.open(std::move(file)))
        return 0;
      Bytes rgba(static_cast<size_t>(gif.width()) * gif.height() * 4);
      int count = 0;
      while (gif.read(rgba.data()))
        ++count;
      return count;
    };
    for (size_t size = 0; size < whole.size(); ++size)
      EXPECT_LE(readAll({whole.begin(),
                         whole.begin() + static_cast<ptrdiff_t>(size)}),
                3);
    // Past the size of the whole, which would only take long.
    for (size_t at = 10; at < whole.size(); ++at) {
      for (const uint8_t wrong : {0x00, 0x2c, 0x7f, 0xff}) {
        Bytes file = whole;
        file[at] = wrong;
        readAll(std::move(file));
      }
    }
  }
  PhGifReader gif;
  EXPECT_FALSE(gif.open({}));
  EXPECT_FALSE(gif.open(Gif(2, 2).done())) << "no picture in it";
  EXPECT_FALSE(
      gif.open(Gif(65535, 65535).add(0, 0, 1, 1, 5, kStays, "r").done()));
}

TEST(PhGifTest, PlaysAsAMovie) {
  const std::string path = written("moves.GIF", threePictures());
  PhMediaDecoder decoder;
  ASSERT_TRUE(decoder.open(path)) << decoder.lastError();
  EXPECT_TRUE(decoder.isOpen());
  EXPECT_TRUE(decoder.info().hasVideo);
  EXPECT_FALSE(decoder.info().hasAudio);
  EXPECT_EQ(decoder.info().width, 3);
  EXPECT_EQ(decoder.info().height, 1);
  EXPECT_DOUBLE_EQ(decoder.info().duration, 0.8);

  double at = -1.0;
  auto image = decoder.readVideoFrame(&at);
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(lettersOf(image->data(), 3), "rrr");
  EXPECT_DOUBLE_EQ(at, 0.0);
  ASSERT_NE(decoder.readVideoFrame(&at), nullptr);
  EXPECT_DOUBLE_EQ(at, 0.1);
  EXPECT_NE(decoder.readVideoFrame(), nullptr);
  EXPECT_EQ(decoder.readVideoFrame(), nullptr);

  // The next lap, as a player that repeats asks for it.
  double landed = -1.0;
  EXPECT_TRUE(decoder.seek(0.0, &landed));
  EXPECT_DOUBLE_EQ(landed, 0.0);
  image = decoder.readVideoFrame();
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(lettersOf(image->data(), 3), "rrr");

  decoder.close();
  EXPECT_FALSE(decoder.isOpen());
  EXPECT_EQ(decoder.readVideoFrame(), nullptr);
}

// One that moves is brought in as a movie, one that does not as a picture.
TEST(PhGifTest, IsAMovieOnlyWhenItMoves) {
  const std::string moves = written("moves.gif", threePictures());
  const std::string still = written("still.gif", kInterlaced);
  EXPECT_EQ(PhAssetTypes::typeForFile(moves), "MovieResource");
  EXPECT_EQ(PhAssetTypes::typeForFile(still), "ImageTextureResource");
  EXPECT_EQ(PhAssetTypes::typeForFile("a.mp4"), "MovieResource");
  EXPECT_EQ(PhAssetTypes::typeForExtension("mp4"), "MovieResource");

  PhMovieResource movie;
  ASSERT_TRUE(movie.loadSource(moves));
  movie.load();
  EXPECT_TRUE(movie.hasVideo());
  EXPECT_FALSE(movie.hasAudio());
  EXPECT_EQ(movie.width(), 3);
  EXPECT_DOUBLE_EQ(movie.duration(), 0.8);
  EXPECT_DOUBLE_EQ(movie.frameRate(), 3 / 0.8);
}
