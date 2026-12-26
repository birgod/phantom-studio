#include "codec/movie/impl/PhProResCodec.hpp"
#include "codec/movie/impl/PhProResEncoder.hpp"
#include "math/PhHalf.hpp"
#include "PhTestDirectories.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Bytes = std::span<const uint8_t>;

uint64_t number(Bytes bytes, size_t at, size_t count) {
  uint64_t value = 0;
  for (size_t i = 0; i < count; ++i)
    value = value << 8 | bytes[at + i];
  return value;
}

// The bits of a slice, nothing but zeros after its end.
class Bits {
public:
  explicit Bits(Bytes bytes) : _bytes(bytes) {}
  uint32_t take(int count) {
    uint32_t value = 0;
    for (; count > 0; --count, ++_at)
      value = value << 1 | bit(_at);
    return value;
  }
  bool isAtEnd() const {
    if (_at + 32 <= _bytes.size() * 8)
      return false;
    for (size_t i = _at; i < _bytes.size() * 8; ++i)
      if (bit(i) != 0)
        return false;
    return true;
  }
  uint32_t golomb(int order) {
    int zeros = 0;
    while (zeros < 32 && take(1) == 0)
      ++zeros;
    return (1u << (zeros + order) | take(zeros + order)) - (1u << order);
  }
  uint32_t combined(int lastRice, int rice, int exponential) {
    for (int q = 0; q <= lastRice; ++q)
      if (take(1) == 1)
        return static_cast<uint32_t>(q) << rice | take(rice);
    return golomb(exponential) + (static_cast<uint32_t>(lastRice + 1) << rice);
  }

private:
  uint32_t bit(size_t at) const {
    return at / 8 < _bytes.size() ? _bytes[at / 8] >> (7 - at % 8) & 1u : 0u;
  }
  Bytes _bytes;
  size_t _at = 0;
};

// A frame read as SMPTE RDD 36 has it, as plainly as can be: nothing here is
// the encoder's.
struct Decoded {
  int width = 0, height = 0;
  int chroma = 0, version = 0, alphaKind = 0, rate = 0;
  int primaries = 0, transfer = 0, matrix = 0;
  int quantizer = 0;
  size_t colourBytes = 0;
  // 0 to 1, and -0.5 to 0.5.
  std::vector<double> bright, blue, red;
  std::vector<int> alpha;
  int chromaWidth = 0;

  std::array<double, 3> rgb(int x, int y) const {
    const size_t at = static_cast<size_t>(y * width + x);
    const size_t half =
        static_cast<size_t>(y * chromaWidth + (chroma == 3 ? x : x / 2));
    const double kr = matrix == 9 ? 0.2627 : 0.2126;
    const double kb = matrix == 9 ? 0.0593 : 0.0722;
    const double l = bright[at];
    const double r = l + red[half] * 2.0 * (1.0 - kr);
    const double b = l + blue[half] * 2.0 * (1.0 - kb);
    return {r, (l - kr * r - kb * b) / (1.0 - kr - kb), b};
  }
};

int signedOf(uint32_t n) {
  return n % 2 == 0 ? static_cast<int>(n / 2) : -static_cast<int>(n / 2 + 1);
}

std::vector<int> readCoefficients(Bytes bytes, int blocks) {
  Bits bits(bytes);
  std::vector<int> all(static_cast<size_t>(blocks) * 64, 0);
  all[0] = signedOf(bits.golomb(5));
  int difference = 3;
  size_t n = 1;
  for (; n < static_cast<size_t>(blocks); ++n) {
    const int size = std::abs(difference);
    const int code = signedOf(size == 0   ? bits.golomb(0)
                              : size == 1 ? bits.golomb(1)
                              : size == 2 ? bits.combined(1, 2, 3)
                                          : bits.golomb(3));
    difference = difference < 0 ? -code : code;
    all[n] = all[n - 1] + difference;
  }
  uint32_t run = 4, level = 1;
  while (!bits.isAtEnd()) {
    run = run <= 1    ? bits.combined(2, 0, 1)
          : run <= 3  ? bits.combined(1, 0, 1)
          : run == 4  ? bits.golomb(0)
          : run <= 8  ? bits.combined(1, 1, 2)
          : run <= 14 ? bits.golomb(1)
                      : bits.golomb(2);
    level = level == 0   ? bits.combined(2, 0, 2)
            : level == 1 ? bits.combined(1, 0, 1)
            : level == 2 ? bits.combined(2, 0, 1)
            : level == 3 ? bits.golomb(0)
            : level <= 7 ? bits.golomb(1)
                         : bits.golomb(2);
    n += run;
    const int value = static_cast<int>(level) + 1;
    all.at(n++) = bits.take(1) == 1 ? -value : value;
  }
  return all;
}

// Values of the `index`th block, by the inverse transform as it is written.
std::array<double, 64> blockOf(const std::vector<int> &all, int blocks,
                               int index, double scale) {
  static constexpr int kScan[64] = {
      0,  1,  4,  5,  16, 17, 21, 22, 2,  3,  6,  7,  18, 20, 23, 28,
      8,  9,  12, 13, 19, 24, 27, 29, 10, 11, 14, 15, 25, 26, 30, 31,
      32, 33, 37, 38, 45, 46, 53, 54, 34, 36, 39, 44, 47, 52, 55, 60,
      35, 40, 43, 48, 51, 56, 59, 61, 41, 42, 49, 50, 57, 58, 62, 63};
  static const auto kCosines = [] {
    std::array<std::array<double, 8>, 8> c{};
    for (int x = 0; x < 8; ++x)
      for (int u = 0; u < 8; ++u)
        c[x][u] = (u == 0 ? std::numbers::sqrt2 / 2.0 : 1.0) / 2.0 *
                  std::cos((2 * x + 1) * u * std::numbers::pi / 16.0);
    return c;
  }();
  std::array<double, 64> out{};
  for (int v = 0; v < 8; ++v)
    for (int u = 0; u < 8; ++u) {
      const double f =
          all[static_cast<size_t>(kScan[v * 8 + u] * blocks + index)] * scale;
      if (f == 0.0)
        continue;
      for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
          out[static_cast<size_t>(y * 8 + x)] +=
              f * kCosines[y][v] * kCosines[x][u];
    }
  return out;
}

Decoded decode(Bytes frame) {
  Decoded d;
  EXPECT_EQ(number(frame, 0, 4), frame.size());
  EXPECT_EQ(std::string(frame.begin() + 4, frame.begin() + 8), "icpf");
  const Bytes head = frame.subspan(8);
  const size_t headSize = number(head, 0, 2);
  d.version = head[3];
  d.width = static_cast<int>(number(head, 8, 2));
  d.height = static_cast<int>(number(head, 10, 2));
  d.chroma = head[12] >> 6;
  EXPECT_EQ(head[12] >> 2 & 3, 0) << "it is not interlaced";
  d.rate = head[13] & 15;
  d.primaries = head[14], d.transfer = head[15], d.matrix = head[16];
  d.alphaKind = head[17] & 15;
  EXPECT_EQ(head[19], 3) << "both matrices";
  const int weight = head[20];
  EXPECT_TRUE(std::all_of(head.begin() + 20, head.begin() + 148,
                          [&](uint8_t w) { return w == weight; }));

  const Bytes picture = head.subspan(headSize);
  EXPECT_EQ(number(picture, 1, 4), picture.size());
  const int mostInSlice = 1 << (picture[7] >> 4 & 3);
  const int columns = (d.width + 15) / 16, rows = (d.height + 15) / 16;
  std::vector<int> slices;
  for (int left = columns, size = mostInSlice; left > 0; size /= 2)
    for (; left >= size; left -= size)
      slices.push_back(size);
  EXPECT_EQ(number(picture, 5, 2), slices.size() * rows);

  const int coloured = d.chroma == 3 ? 4 : 2;
  d.chromaWidth = d.chroma == 3 ? d.width : (d.width + 1) / 2;
  const auto pixels = static_cast<size_t>(d.width * d.height);
  d.bright.resize(pixels);
  d.alpha.resize(pixels, 65535);
  d.blue.resize(static_cast<size_t>(d.chromaWidth * d.height));
  d.red = d.blue;
  size_t table = picture[0] >> 3;
  size_t at = table + slices.size() * rows * 2;
  for (int row = 0; row < rows; ++row) {
    int column = 0;
    for (const int count : slices) {
      const Bytes slice = picture.subspan(at, number(picture, table, 2));
      table += 2;
      at += slice.size();
      d.quantizer = slice[1];
      const int scale =
          d.quantizer <= 128 ? d.quantizer : 128 + 4 * (d.quantizer - 128);
      size_t from = slice[0] >> 3;
      size_t sizes[3] = {number(slice, 2, 2), number(slice, 4, 2), 0};
      sizes[2] = d.alphaKind != 0 ? number(slice, 6, 2)
                                  : slice.size() - from - sizes[0] - sizes[1];
      for (int p = 0; p < 3; ++p) {
        const int each = p == 0 ? 4 : coloured;
        const auto all =
            readCoefficients(slice.subspan(from, sizes[p]), each * count);
        from += sizes[p];
        d.colourBytes += sizes[p];
        auto &plane = p == 0 ? d.bright : p == 1 ? d.blue : d.red;
        const int planeWidth = p == 0 ? d.width : d.chromaWidth;
        const int across = each == 2 ? 8 : 16;
        for (int i = 0; i < each * count; ++i) {
          const auto values =
              blockOf(all, each * count, i, weight * scale / 8.0);
          const int b = i % each;
          const int bx = p == 0 ? b % 2 : b / 2, by = p == 0 ? b / 2 : b % 2;
          const int x0 = (column + i / each) * across + bx * 8;
          const int y0 = row * 16 + by * 8;
          for (int y = 0; y < 8 && y0 + y < d.height; ++y)
            for (int x = 0; x < 8 && x0 + x < planeWidth; ++x) {
              const double v =
                  (values[static_cast<size_t>(y * 8 + x)] + 256.0) / 2.0;
              plane[static_cast<size_t>((y0 + y) * planeWidth + x0 + x)] =
                  p == 0 ? (v - 16.0) / 219.0 : (v - 128.0) / 224.0;
            }
        }
      }
      if (d.alphaKind != 0) {
        EXPECT_EQ(d.alphaKind, 2);
        Bits bits(slice.subspan(from));
        const int lines = std::min(16, d.height - row * 16);
        const int most = count * 16 * lines;
        int value = -1;
        for (int n = 0; n < most;) {
          if (bits.take(1) == 1) {
            value = static_cast<int>(
                (static_cast<uint32_t>(value) + bits.take(16)) & 0xffff);
          } else {
            const auto code = static_cast<int>(bits.take(7));
            value += code % 2 == 0 ? code / 2 + 1 : -(code / 2 + 1);
          }
          int run = 1;
          if (bits.take(1) == 0) {
            run = static_cast<int>(bits.take(4));
            run = (run == 0 ? static_cast<int>(bits.take(11)) : run) + 1;
          }
          for (; run > 0; --run, ++n) {
            const int x = column * 16 + n % (count * 16);
            const int y = row * 16 + n / (count * 16);
            if (n < most && x < d.width)
              d.alpha[static_cast<size_t>(y * d.width + x)] = value;
          }
        }
      }
      column += count;
    }
  }
  EXPECT_EQ(at, picture.size());
  return d;
}

struct Pixel {
  double r = 0, g = 0, b = 0, a = 1;
};

// As a writer is given them: scaled by the alpha.
std::vector<uint16_t> drawn(const PhMovieFormat &format,
                            const std::function<Pixel(int, int)> &draw) {
  std::vector<uint16_t> pixels;
  for (int y = 0; y < format.height; ++y)
    for (int x = 0; x < format.width; ++x) {
      const Pixel p = draw(x, y);
      for (const double v : {p.r * p.a, p.g * p.a, p.b * p.a, p.a})
        pixels.push_back(phFloatToHalf(static_cast<float>(v)));
    }
  return pixels;
}

PhMovieFormat formatOf(int width, int height, bool alpha) {
  PhMovieFormat format;
  format.width = width;
  format.height = height;
  format.alpha = alpha;
  format.frameRate = {30000, 1001};
  std::string error;
  EXPECT_TRUE(PhProResCodec().accept("a.mov", format, error)) << error;
  EXPECT_TRUE(format.halfFloats);
  return format;
}

Pixel slope(int x, int y) {
  return {0.1 + x * 0.008, 0.9 - y * 0.015,
          0.5 + 0.2 * std::sin(x * 0.1 + y * 0.07),
          std::clamp(1.4 - std::hypot(x - 40.0, y - 20.0) / 20.0, 0.0, 1.0)};
}

// The parts of a movie by name.
class Movie {
public:
  explicit Movie(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(file), {});
  }
  // What is in the `index`th box of the first name, and in that...
  Bytes find(std::initializer_list<const char *> names, int index = 0) const {
    Bytes in = bytes;
    for (const std::string name : names) {
      size_t at = 0;
      int skip = name == "trak" ? index : 0;
      for (;;) {
        if (at + 8 > in.size())
          return {};
        size_t size = number(in, at, 4), head = 8;
        if (size == 1)
          size = number(in, at + 8, 8), head = 16;
        const std::string found(in.begin() + static_cast<ptrdiff_t>(at + 4),
                                in.begin() + static_cast<ptrdiff_t>(at + 8));
        if (found == name && skip-- == 0) {
          in = in.subspan(at + head, size - head);
          break;
        }
        at += size;
      }
    }
    return in;
  }
  std::vector<uint8_t> bytes;
};
} // namespace

TEST(PhProResTest, ASeeThroughPictureKeepsItsColourAndAllOfItsAlpha) {
  // Neither side a whole number of macroblocks.
  const PhMovieFormat format = formatOf(93, 45, true);
  const auto pixels = drawn(format, slope);
  PhProResEncoder encoder(format);
  const Decoded d = decode(encoder.encode(pixels.data()));
  EXPECT_EQ(d.width, 93);
  EXPECT_EQ(d.height, 45);
  EXPECT_EQ(d.version, 1);
  EXPECT_EQ(d.chroma, 3);
  EXPECT_EQ(d.rate, 4);
  int clear = 0;
  for (int y = 0; y < d.height; ++y)
    for (int x = 0; x < d.width; ++x) {
      const auto at = static_cast<size_t>(y * d.width + x);
      const float a = phHalfToFloat(pixels[at * 4 + 3]);
      ASSERT_EQ(d.alpha[at], std::lround(a * 65535.0f)) << x << ", " << y;
      clear += a == 0.0f ? 1 : 0;
      if (a < 0.05f)
        continue;
      const Pixel p = slope(x, y);
      const auto rgb = d.rgb(x, y);
      ASSERT_NEAR(rgb[0], p.r, 0.006) << x << ", " << y;
      ASSERT_NEAR(rgb[1], p.g, 0.006) << x << ", " << y;
      ASSERT_NEAR(rgb[2], p.b, 0.006) << x << ", " << y;
    }
  EXPECT_GT(clear, 500);
}

TEST(PhProResTest, AnyOtherPictureHasHalfItsColourAcross) {
  const PhMovieFormat format = formatOf(150, 40, false);
  PhProResEncoder encoder(format);
  const Decoded d = decode(encoder.encode(drawn(format, [](int x, int y) {
                                            Pixel p = slope(x / 2, y);
                                            p.a = 1.0;
                                            return p;
                                          }).data()));
  EXPECT_EQ(d.version, 0);
  EXPECT_EQ(d.chroma, 2);
  EXPECT_EQ(d.alphaKind, 0);
  for (int y = 0; y < d.height; ++y)
    for (int x = 0; x < d.width; ++x) {
      const Pixel p = slope(x / 2, y);
      const auto rgb = d.rgb(x, y);
      ASSERT_NEAR(rgb[0], p.r, 0.012) << x << ", " << y;
      ASSERT_NEAR(rgb[1], p.g, 0.012) << x << ", " << y;
      ASSERT_NEAR(rgb[2], p.b, 0.012) << x << ", " << y;
    }
}

TEST(PhProResTest, IsFinerThanEightBits) {
  // A slope over a fifth of what 8 bits tell apart.
  const PhMovieFormat format = formatOf(256, 16, false);
  PhProResEncoder encoder(format);
  const Decoded d = decode(encoder.encode(drawn(format, [](int x, int) {
                                            const double v = 0.3 + x * 3e-6;
                                            return Pixel{v, v, v, 1.0};
                                          }).data()));
  EXPECT_GT(d.bright[250] - d.bright[5], 0.0005);
  EXPECT_LT(d.bright[250] - d.bright[5], 0.001);
}

TEST(PhProResTest, NoiseIsKeptWithinTheBitrate) {
  PhMovieFormat format = formatOf(640, 368, true);
  std::mt19937 random(7);
  std::uniform_real_distribution<double> any(0.0, 1.0);
  const auto noise = drawn(format, [&](int, int) {
    return Pixel{any(random), any(random), any(random), 1.0};
  });
  const auto even =
      drawn(format, [](int, int) { return Pixel{0.2, 0.4, 0.6, 1.0}; });
  const double fps = format.frameRate.toFps();
  int coarser = 0;
  for (const int megabits : {200, 100, 50}) {
    format.bitrate = megabits * 1000000;
    PhProResEncoder encoder(format);
    const Decoded d = decode(encoder.encode(noise.data()));
    const double given = format.bitrate / fps / 8.0;
    EXPECT_LE(static_cast<double>(d.colourBytes), given * 1.11) << megabits;
    EXPECT_GE(static_cast<double>(d.colourBytes), given * 0.75) << megabits;
    EXPECT_GT(d.quantizer, coarser) << megabits;
    coarser = d.quantizer;
    // What is there matters, and not what was before it.
    const std::vector<uint8_t> first = encoder.encode(even.data());
    EXPECT_EQ(encoder.quantizer(), 1);
    encoder.encode(noise.data());
    EXPECT_EQ(encoder.quantizer(), d.quantizer);
    EXPECT_EQ(encoder.encode(even.data()), first);
  }
}

TEST(PhProResTest, WhatIsNoNumberIsBlack) {
  const PhMovieFormat format = formatOf(16, 16, true);
  std::vector<uint16_t> pixels(16 * 16 * 4, phFloatToHalf(1.0f));
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = 0x7e00;     // no number
    pixels[i + 1] = 0xc000; // -2
    pixels[i + 2] = 0x7c00; // without end
  }
  PhProResEncoder encoder(format);
  const Decoded d = decode(encoder.encode(pixels.data()));
  const auto rgb = d.rgb(5, 5);
  EXPECT_NEAR(rgb[0], 0.0, 0.005);
  EXPECT_NEAR(rgb[1], 0.0, 0.005);
  EXPECT_NEAR(rgb[2], 1.0, 0.005);
  EXPECT_EQ(d.alpha[0], 65535);
}

TEST(PhProResTest, SaysWhichSignalItIs) {
  for (const auto transfer : {PhColorTransfer::Pq, PhColorTransfer::Hlg}) {
    PhMovieFormat format;
    format.width = format.height = 32;
    format.color = {PhColorPrimaries::BT2020, transfer};
    std::string error;
    ASSERT_TRUE(PhProResCodec().accept("a.mov", format, error)) << error;
    PhProResEncoder encoder(format);
    const Decoded d = decode(encoder.encode(drawn(format, [](int, int) {
                                              return Pixel{0.7, 0.3, 0.2, 1.0};
                                            }).data()));
    EXPECT_EQ(d.primaries, 9);
    EXPECT_EQ(d.transfer, transfer == PhColorTransfer::Pq ? 16 : 18);
    EXPECT_EQ(d.matrix, 9);
    EXPECT_NEAR(d.rgb(9, 9)[0], 0.7, 0.005);
    EXPECT_NEAR(d.rgb(9, 9)[2], 0.2, 0.005);
    format.alpha = true;
    EXPECT_FALSE(PhProResCodec().accept("a.mov", format, error));
    EXPECT_FALSE(error.empty());
  }
}

TEST(PhProResTest, AMovieHasEachPictureAndSoundInItsPlace) {
  const PhMovieFormat format = formatOf(64, 48, true);
  const auto path = phTestFile("a.mov");
  std::string error;
  auto writer = PhProResCodec().create(path, format, error);
  ASSERT_NE(writer, nullptr) << error;
  constexpr int kFrames = 7;
  int sounded = 0;
  std::vector<int> lengths;
  for (int i = 0; i < kFrames; ++i) {
    const auto pixels =
        drawn(format, [&](int, int) { return Pixel{i / 10.0, 0.5, 0.5, 1.0}; });
    ASSERT_TRUE(
        writer->writeFrame(reinterpret_cast<const uint8_t *>(pixels.data())));
    const int until = static_cast<int>(std::lround((i + 1) * 1601.6));
    std::vector<float> sound;
    for (; sounded < until; ++sounded) {
      sound.push_back(static_cast<float>(sounded) / 20000.0f);
      sound.push_back(-2.0f); // past full scale
    }
    lengths.push_back(static_cast<int>(sound.size() / 2));
    ASSERT_TRUE(writer->writeSound(sound.data(), lengths.back()));
  }
  ASSERT_TRUE(writer->finish()) << writer->error();

  const Movie movie(path);
  const Bytes file = movie.bytes;
  const Bytes all = movie.find({"moov", "mvhd"});
  EXPECT_EQ(number(all, 12, 4), 30000u);
  const auto table = [&](int track, const char *name) {
    return movie.find({"moov", "trak", "mdia", "minf", "stbl", name}, track);
  };
  // A length for all of them.
  EXPECT_EQ(number(table(0, "stts"), 8, 4), uint64_t{kFrames});
  EXPECT_EQ(number(table(0, "stts"), 12, 4), 1001u);
  const Bytes described = table(0, "stsd");
  EXPECT_EQ(std::string(described.begin() + 12, described.begin() + 16),
            "ap4h");
  EXPECT_EQ(number(described, 8 + 32, 2), 64u);
  EXPECT_EQ(number(described, 8 + 34, 2), 48u);
  EXPECT_EQ(number(described, 8 + 82, 2), 32u) << "bits, the alpha's too";
  const Bytes sizes = table(0, "stsz"), places = table(0, "co64");
  ASSERT_EQ(number(places, 4, 4), uint64_t{kFrames});
  for (size_t i = 0; i < kFrames; ++i) {
    const Decoded d = decode(file.subspan(number(places, 8 + i * 8, 8),
                                          number(sizes, 12 + i * 4, 4)));
    EXPECT_NEAR(d.rgb(20, 20)[0], static_cast<double>(i) / 10.0, 0.005) << i;
  }

  // The sound by the runs of its chunks.
  const Bytes sound = table(1, "stsd");
  EXPECT_EQ(std::string(sound.begin() + 12, sound.begin() + 16), "lpcm");
  EXPECT_EQ(std::bit_cast<double>(number(sound, 8 + 40, 8)), 48000.0);
  EXPECT_EQ(number(table(1, "stts"), 8, 4), static_cast<uint64_t>(sounded));
  const Bytes runs = table(1, "stsc"), chunks = table(1, "co64");
  ASSERT_EQ(number(chunks, 4, 4), uint64_t{kFrames});
  int at = 0;
  for (size_t chunk = 1; chunk <= kFrames; ++chunk) {
    int length = 0;
    for (size_t i = 0; i < number(runs, 4, 4); ++i)
      if (number(runs, 8 + i * 12, 4) <= chunk)
        length = static_cast<int>(number(runs, 12 + i * 12, 4));
    ASSERT_EQ(length, lengths[chunk - 1]) << chunk;
    const size_t place = number(chunks, chunk * 8, 8);
    const auto sample = [&](size_t i) {
      const Bytes b = file.subspan(place + i * 3, 3);
      return static_cast<int32_t>(static_cast<uint32_t>(b[0]) << 8 |
                                  static_cast<uint32_t>(b[1]) << 16 |
                                  static_cast<uint32_t>(b[2]) << 24) /
             256 / 8388607.0;
    };
    EXPECT_NEAR(sample(0), at / 20000.0, 1e-6) << chunk;
    EXPECT_NEAR(sample(1), -1.0, 1e-6) << chunk;
    at += length;
  }
  EXPECT_EQ(at, sounded);
}

TEST(PhProResTest, AFileThatCannotBeWrittenSaysWhich) {
  std::string error;
  const auto path = phTestFile("a.mov").parent_path() / "nowhere" / "b.mov";
  EXPECT_EQ(PhProResCodec().create(path, formatOf(16, 16, false), error),
            nullptr);
  EXPECT_NE(error.find("b.mov"), std::string::npos) << error;
}
