#include "core/PhYuvConversion.hpp"

#include "simd/PhSimd.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr PhYuvEncoding kBt601{PhYuvMatrix::BT601, false};
constexpr PhYuvEncoding kBt709{PhYuvMatrix::BT709, false};

const std::array<PhYuvEncoding, 6> kEveryEncoding = {
    PhYuvEncoding{PhYuvMatrix::BT601, false},
    PhYuvEncoding{PhYuvMatrix::BT709, false},
    PhYuvEncoding{PhYuvMatrix::BT2020, false},
    PhYuvEncoding{PhYuvMatrix::BT601, true},
    PhYuvEncoding{PhYuvMatrix::BT709, true},
    PhYuvEncoding{PhYuvMatrix::BT2020, true}};

std::string nameOf(const PhYuvEncoding &encoding) {
  const char *matrix = encoding.matrix == PhYuvMatrix::BT601   ? "BT.601"
                       : encoding.matrix == PhYuvMatrix::BT709 ? "BT.709"
                                                               : "BT.2020";
  return std::format("{} {}", matrix, encoding.fullRange ? "full" : "video");
}

// Runs a case on each instruction set this machine has, then puts the best
// back.
struct PhYuvConversionOnEachSet : ::testing::Test {
  void TearDown() override { phSimdUseTarget(""); }
};

std::vector<uint8_t> noise(size_t bytes, uint32_t seed) {
  std::vector<uint8_t> out(bytes);
  for (uint8_t &value : out) {
    seed = seed * 1664525u + 1013904223u;
    value = static_cast<uint8_t>(seed >> 24);
  }
  return out;
}

// The definitions, in doubles.
struct Weights {
  double kr, kg, kb;
};
Weights weightsOf(PhYuvMatrix matrix) {
  if (matrix == PhYuvMatrix::BT601)
    return {0.299, 0.587, 0.114};
  if (matrix == PhYuvMatrix::BT2020)
    return {0.2627, 1.0 - 0.2627 - 0.0593, 0.0593};
  return {0.2126, 1.0 - 0.2126 - 0.0722, 0.0722};
}
uint8_t roundToByte(double value) {
  return static_cast<uint8_t>(std::clamp(std::lround(value), 0l, 255l));
}

// B, G, R from Y'CbCr.
std::array<uint8_t, 3> decodeReference(int y, int cb, int cr,
                                       const PhYuvEncoding &encoding) {
  const Weights w = weightsOf(encoding.matrix);
  const double luma = encoding.fullRange ? y / 255.0 : (y - 16) / 219.0; // 0..1
  const double scale = encoding.fullRange ? 255.0 : 224.0;
  const double pb = (cb - 128) / scale, pr = (cr - 128) / scale; // -0.5..0.5
  const double red = luma + 2.0 * (1.0 - w.kr) * pr;
  const double blue = luma + 2.0 * (1.0 - w.kb) * pb;
  const double green = (luma - w.kr * red - w.kb * blue) / w.kg;
  return {roundToByte(blue * 255.0), roundToByte(green * 255.0),
          roundToByte(red * 255.0)};
}

// Y, Cb, Cr from R, G, B (0..255, a pair's average for the chroma).
std::array<uint8_t, 3> encodeReference(double r, double g, double b,
                                       const PhYuvEncoding &encoding) {
  const Weights w = weightsOf(encoding.matrix);
  const double luma = (w.kr * r + w.kg * g + w.kb * b) / 255.0;
  const double pb = (b / 255.0 - luma) / (2.0 * (1.0 - w.kb));
  const double pr = (r / 255.0 - luma) / (2.0 * (1.0 - w.kr));
  if (encoding.fullRange)
    return {roundToByte(luma * 255.0), roundToByte(128.0 + pb * 255.0),
            roundToByte(128.0 + pr * 255.0)};
  return {roundToByte(16.0 + luma * 219.0), roundToByte(128.0 + pb * 224.0),
          roundToByte(128.0 + pr * 224.0)};
}

// The same at ten bits: video range is 64..940 for luma and 64..960 for
// chroma, full range 0..1023 around 512.
std::array<int, 3> encodeReference10(double r, double g, double b,
                                     const PhYuvEncoding &encoding) {
  const Weights w = weightsOf(encoding.matrix);
  const double luma = (w.kr * r + w.kg * g + w.kb * b) / 255.0;
  const double pb = (b / 255.0 - luma) / (2.0 * (1.0 - w.kb));
  const double pr = (r / 255.0 - luma) / (2.0 * (1.0 - w.kr));
  const auto tenBits = [](double value) {
    return static_cast<int>(std::clamp(std::lround(value), 0l, 1023l));
  };
  if (encoding.fullRange)
    return {tenBits(luma * 1023.0), tenBits(512.0 + pb * 1023.0),
            tenBits(512.0 + pr * 1023.0)};
  return {tenBits(64.0 + luma * 876.0), tenBits(512.0 + pb * 896.0),
          tenBits(512.0 + pr * 896.0)};
}

// The samples of a v210 row, in UYVY's order: three to a little-endian word.
std::vector<int> unpackV210(const uint8_t *row, int groups) {
  std::vector<int> samples;
  for (int word = 0; word < groups * 4; ++word) {
    const uint32_t packed = row[word * 4] | row[word * 4 + 1] << 8 |
                            row[word * 4 + 2] << 16 |
                            static_cast<uint32_t>(row[word * 4 + 3]) << 24;
    EXPECT_EQ(packed >> 30, 0u) << "word " << word << "'s top bits";
    for (int shift : {0, 10, 20})
      samples.push_back(static_cast<int>(packed >> shift & 0x3ff));
  }
  return samples;
}

// Within one step: the conversions are fixed point.
void expectNear(uint8_t actual, int expected, const std::string &what) {
  EXPECT_LE(std::abs(static_cast<int>(actual) - expected), 1)
      << what << ": " << static_cast<int>(actual) << ", wanted " << expected;
}

// A width x height picture of one UYVY pair repeated, rows `stride` apart.
std::vector<uint8_t> uyvyOf(int width, int height, int stride, uint8_t y,
                            uint8_t cb, uint8_t cr) {
  std::vector<uint8_t> pixels(static_cast<size_t>(stride) * height, 0);
  for (int row = 0; row < height; ++row)
    for (int x = 0; x < width; x += 2) {
      uint8_t *pair = pixels.data() + static_cast<size_t>(row) * stride + x * 2;
      pair[0] = cb;
      pair[1] = y;
      pair[2] = cr;
      pair[3] = y;
    }
  return pixels;
}

} // namespace

TEST(PhYuvConversionTest, GuessesTheMatrixFromTheRaster) {
  EXPECT_EQ(phGuessYuvMatrix(720, 486), PhYuvMatrix::BT601);
  EXPECT_EQ(phGuessYuvMatrix(720, 576), PhYuvMatrix::BT601);
  EXPECT_EQ(phGuessYuvMatrix(1280, 720), PhYuvMatrix::BT709);
  EXPECT_EQ(phGuessYuvMatrix(1920, 1080), PhYuvMatrix::BT709);
  EXPECT_EQ(phGuessYuvMatrix(3840, 2160), PhYuvMatrix::BT709);
}

// Video range: Y 16 is black, 235 white, and Cb = Cr = 128 grey.
TEST(PhYuvConversionTest, UyvyBecomesBgraAtVideoRange) {
  constexpr int kWidth = 64, kHeight = 2;
  for (const PhYuvEncoding &encoding : {kBt601, kBt709})
    for (const auto &[y, level] : {std::pair{16, 0}, std::pair{235, 255}}) {
      const std::vector<uint8_t> uyvy = uyvyOf(
          kWidth, kHeight, kWidth * 2, static_cast<uint8_t>(y), 128, 128);
      std::vector<uint8_t> bgra(kWidth * kHeight * 4, 7);
      ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kWidth * 2, bgra.data(),
                                      kWidth * 4, kWidth, kHeight, encoding));
      for (int pixel : {0, 1, kWidth * kHeight - 1}) {
        expectNear(bgra[pixel * 4 + 0], level, "blue");
        expectNear(bgra[pixel * 4 + 1], level, "green");
        expectNear(bgra[pixel * 4 + 2], level, "red");
        EXPECT_EQ(bgra[pixel * 4 + 3], 255);
      }
    }

  // Cr above the middle is red: the channel order is B, G, R, A.
  const std::vector<uint8_t> uyvy =
      uyvyOf(kWidth, kHeight, kWidth * 2, 81, 90, 240); // BT.601 red
  std::vector<uint8_t> bgra(kWidth * kHeight * 4);
  ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kWidth * 2, bgra.data(),
                                  kWidth * 4, kWidth, kHeight, kBt601));
  EXPECT_GT(bgra[2], 240) << "red";
  EXPECT_LT(bgra[1], 16) << "green";
  EXPECT_LT(bgra[0], 16) << "blue";
}

// The matrix is the signal's: BT.709's pure colours come out pure, where
// BT.601's matrix (what both card plugins used to apply to everything) tints
// them, and saturated blue reaches the top, where libyuv's clamped blue
// factor fell 12 steps short.
TEST(PhYuvConversionTest, Bt709PrimariesComeOutPure) {
  struct Primary {
    uint8_t y, cb, cr;
    std::array<int, 3> bgr;
  };
  // BT.709 video range red, green and blue.
  for (const Primary &primary :
       {Primary{63, 102, 240, {0, 0, 255}}, Primary{173, 42, 26, {0, 255, 0}},
        Primary{32, 240, 118, {255, 0, 0}}}) {
    const std::vector<uint8_t> uyvy =
        uyvyOf(32, 1, 64, primary.y, primary.cb, primary.cr);
    std::vector<uint8_t> bgra(32 * 4);
    ASSERT_TRUE(
        phConvertUyvyToBgra(uyvy.data(), 64, bgra.data(), 128, 32, 1, kBt709));
    for (int channel = 0; channel < 3; ++channel)
      EXPECT_LE(std::abs(bgra[channel] - primary.bgr[channel]), 2)
          << "channel " << channel << " of Y " << int(primary.y) << ": "
          << int(bgra[channel]);

    ASSERT_TRUE(
        phConvertUyvyToBgra(uyvy.data(), 64, bgra.data(), 128, 32, 1, kBt601));
    int largestError = 0;
    for (int channel = 0; channel < 3; ++channel)
      largestError = std::max(largestError,
                              std::abs(bgra[channel] - primary.bgr[channel]));
    EXPECT_GE(largestError, 8) << "BT.601 should not fit BT.709's primaries";
  }
}

// Every matrix and range against the definition in doubles, over noise, on
// every instruction set: a row long enough for whole vectors and with a
// ragged end, and an odd width whose last pair holds one pixel.
TEST_F(PhYuvConversionOnEachSet, UyvyToBgraFollowsTheDefinition) {
  for (const std::string &target : phSimdTargets()) {
    ASSERT_TRUE(phSimdUseTarget(target));
    for (const PhYuvEncoding &encoding : kEveryEncoding)
      for (int width : {1, 2, 37, 1001}) {
        const int stride = (width + 1) / 2 * 4;
        const std::vector<uint8_t> uyvy =
            noise(static_cast<size_t>(stride) * 2, width);
        std::vector<uint8_t> bgra(static_cast<size_t>(width) * 2 * 4 + 4, 7);
        ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), stride, bgra.data(),
                                        width * 4, width, 2, encoding));
        for (int row = 0; row < 2; ++row)
          for (int x = 0; x < width; ++x) {
            const uint8_t *pair =
                uyvy.data() + static_cast<size_t>(row) * stride + x / 2 * 4;
            const auto expected = decodeReference(pair[x % 2 == 0 ? 1 : 3],
                                                  pair[0], pair[2], encoding);
            const uint8_t *pixel =
                bgra.data() + (static_cast<size_t>(row) * width + x) * 4;
            for (int channel = 0; channel < 3; ++channel)
              ASSERT_LE(std::abs(pixel[channel] - expected[channel]), 1)
                  << std::format("{}, {}, width {}, pixel {},{} channel {}: "
                                 "{} for {}",
                                 target, nameOf(encoding), width, x, row,
                                 channel, pixel[channel], expected[channel]);
            ASSERT_EQ(pixel[3], 255);
          }
        // Nothing past the picture.
        EXPECT_EQ(bgra.back(), 7) << target << ", width " << width;
      }
  }
}

TEST_F(PhYuvConversionOnEachSet, BgraToUyvyFollowsTheDefinition) {
  for (const std::string &target : phSimdTargets()) {
    ASSERT_TRUE(phSimdUseTarget(target));
    for (const PhYuvEncoding &encoding : kEveryEncoding)
      for (int width : {1, 2, 37, 1001}) {
        const int stride = (width + 1) / 2 * 4;
        const std::vector<uint8_t> bgra =
            noise(static_cast<size_t>(width) * 4, width + 7);
        std::vector<uint8_t> uyvy(static_cast<size_t>(stride) + 4, 7);
        ASSERT_TRUE(phConvertBgraToUyvy(bgra.data(), width * 4, uyvy.data(),
                                        stride, width, 1, encoding));
        for (int x = 0; x < width; x += 2) {
          const uint8_t *left = bgra.data() + static_cast<size_t>(x) * 4;
          // An odd width's last pair repeats its one pixel.
          const uint8_t *right = x + 1 < width ? left + 4 : left;
          const uint8_t *pair = uyvy.data() + static_cast<size_t>(x) * 2;
          const auto average = encodeReference(
              (left[2] + right[2]) / 2.0, (left[1] + right[1]) / 2.0,
              (left[0] + right[0]) / 2.0, encoding);
          const auto first =
              encodeReference(left[2], left[1], left[0], encoding);
          const auto second =
              encodeReference(right[2], right[1], right[0], encoding);
          const auto where = [&](const char *sample) {
            return std::format("{}, {}, width {}, pair at {}: {}", target,
                               nameOf(encoding), width, x, sample);
          };
          ASSERT_LE(std::abs(pair[0] - average[1]), 1) << where("Cb");
          ASSERT_LE(std::abs(pair[1] - first[0]), 1) << where("Y0");
          ASSERT_LE(std::abs(pair[2] - average[2]), 1) << where("Cr");
          ASSERT_LE(std::abs(pair[3] - second[0]), 1) << where("Y1");
        }
        EXPECT_EQ(uyvy.back(), 7) << target << ", width " << width;
      }
  }
}

// v210 over noise, against the definition at ten bits, on every instruction
// set: widths that end a group exactly, part way, and on an odd pixel. The
// last group's pixels past the picture are black, and the row's padding past
// its groups is left alone.
TEST_F(PhYuvConversionOnEachSet, BgraToV210FollowsTheDefinition) {
  for (const std::string &target : phSimdTargets()) {
    ASSERT_TRUE(phSimdUseTarget(target));
    for (const PhYuvEncoding &encoding : kEveryEncoding)
      for (int width : {1, 2, 5, 6, 7, 37, 1001}) {
        const int groups = (width + 5) / 6;
        const int stride = groups * 16 + 8;
        const std::vector<uint8_t> bgra =
            noise(static_cast<size_t>(width) * 4 * 2, width + 11);
        std::vector<uint8_t> v210(static_cast<size_t>(stride) * 2, 7);
        ASSERT_TRUE(phConvertBgraToV210(bgra.data(), width * 4, v210.data(),
                                        stride, width, 2, encoding));
        for (int row = 0; row < 2; ++row) {
          const uint8_t *line = v210.data() + static_cast<size_t>(row) * stride;
          const std::vector<int> samples = unpackV210(line, groups);
          const uint8_t *pixels =
              bgra.data() + static_cast<size_t>(row) * width * 4;
          for (int x = 0; x < groups * 6; x += 2) {
            const int *pair = samples.data() + x * 2;
            const auto where = [&](const char *sample) {
              return std::format("{}, {}, width {}, row {}, pair at {}: {}",
                                 target, nameOf(encoding), width, row, x,
                                 sample);
            };
            if (x >= width) {
              const int black = encoding.fullRange ? 0 : 64;
              ASSERT_EQ(pair[0], 512) << where("Cb past the picture");
              ASSERT_EQ(pair[1], black) << where("Y0 past the picture");
              ASSERT_EQ(pair[2], 512) << where("Cr past the picture");
              ASSERT_EQ(pair[3], black) << where("Y1 past the picture");
              continue;
            }
            const uint8_t *left = pixels + static_cast<size_t>(x) * 4;
            const uint8_t *right = x + 1 < width ? left + 4 : left;
            const auto average = encodeReference10(
                (left[2] + right[2]) / 2.0, (left[1] + right[1]) / 2.0,
                (left[0] + right[0]) / 2.0, encoding);
            const auto first =
                encodeReference10(left[2], left[1], left[0], encoding);
            const auto second =
                encodeReference10(right[2], right[1], right[0], encoding);
            ASSERT_LE(std::abs(pair[0] - average[1]), 1) << where("Cb");
            ASSERT_LE(std::abs(pair[1] - first[0]), 1) << where("Y0");
            ASSERT_LE(std::abs(pair[2] - average[2]), 1) << where("Cr");
            ASSERT_LE(std::abs(pair[3] - second[0]), 1) << where("Y1");
          }
          for (int pad = groups * 16; pad < stride; ++pad)
            ASSERT_EQ(line[pad], 7)
                << target << ", width " << width << ", padding byte " << pad;
        }
      }
  }
}

// From ten bits a channel (an HDR output's RGB10A2), over noise, against the
// same definition: every sample within one step, and none on SDI's reserved
// codes even where the definition reaches them (full range's 0 and 1023).
TEST(PhYuvConversionTest, Rgb10a2ToV210FollowsTheDefinition) {
  for (const PhYuvEncoding &encoding : kEveryEncoding)
    for (int width : {1, 2, 5, 6, 7, 37}) {
      const int groups = (width + 5) / 6;
      const int stride = groups * 16;
      std::vector<uint8_t> words =
          noise(static_cast<size_t>(width) * 4, width + 3);
      // The extremes too, where clamping shows: black and white.
      if (width >= 2) {
        const uint32_t black = 0, white = 0x3fffffffu;
        std::memcpy(words.data(), &black, 4);
        std::memcpy(words.data() + 4, &white, 4);
      }
      std::vector<uint8_t> v210(static_cast<size_t>(stride));
      ASSERT_TRUE(phConvertRgb10a2ToV210(words.data(), width * 4, v210.data(),
                                         stride, width, 1, encoding));
      const std::vector<int> samples = unpackV210(v210.data(), groups);
      const auto channels = [&](int x) {
        uint32_t word;
        std::memcpy(&word, words.data() + static_cast<size_t>(x) * 4, 4);
        // As 8-bit units, which encodeReference10 takes.
        return std::array<double, 3>{(word & 0x3ff) * 255.0 / 1023.0,
                                     (word >> 10 & 0x3ff) * 255.0 / 1023.0,
                                     (word >> 20 & 0x3ff) * 255.0 / 1023.0};
      };
      const auto legal = [](int value) { return std::clamp(value, 4, 1019); };
      for (int x = 0; x < width; x += 2) {
        const auto left = channels(x);
        const auto right = channels(x + 1 < width ? x + 1 : x);
        const auto average = encodeReference10(
            (left[0] + right[0]) / 2.0, (left[1] + right[1]) / 2.0,
            (left[2] + right[2]) / 2.0, encoding);
        const auto first =
            encodeReference10(left[0], left[1], left[2], encoding);
        const auto second =
            encodeReference10(right[0], right[1], right[2], encoding);
        const int *pair = samples.data() + x * 2;
        const std::string where =
            std::format("{}, width {}, pair at {}", nameOf(encoding), width, x);
        EXPECT_LE(std::abs(pair[0] - legal(average[1])), 1) << where << ": Cb";
        EXPECT_LE(std::abs(pair[1] - legal(first[0])), 1) << where << ": Y0";
        EXPECT_LE(std::abs(pair[2] - legal(average[2])), 1) << where << ": Cr";
        EXPECT_LE(std::abs(pair[3] - legal(second[0])), 1) << where << ": Y1";
      }
      for (int sample : samples) {
        EXPECT_GE(sample, 4) << nameOf(encoding) << ", width " << width;
        EXPECT_LE(sample, 1019) << nameOf(encoding) << ", width " << width;
      }
    }
}

// P010 from the same ten bits, over noise and odd sizes, against the same
// definition: luma per pixel, chroma from each 2x2 block's average (an odd
// edge repeating its last column or row), every sample within one step, its
// ten bits at the top of sixteen, and the rows' padding left alone.
TEST(PhYuvConversionTest, Rgb10a2ToP010FollowsTheDefinition) {
  for (const PhYuvEncoding &encoding : kEveryEncoding)
    for (int width : {1, 2, 5, 6, 37})
      for (int height : {1, 2, 3}) {
        const int chromaWidth = (width + 1) / 2;
        const int chromaHeight = (height + 1) / 2;
        const int lumaStride = width * 2 + 6;
        const int chromaStride = chromaWidth * 4 + 6;
        std::vector<uint8_t> words =
            noise(static_cast<size_t>(width) * height * 4, width * 7 + height);
        if (width >= 2) {
          const uint32_t black = 0, white = 0x3fffffffu;
          std::memcpy(words.data(), &black, 4);
          std::memcpy(words.data() + 4, &white, 4);
        }
        std::vector<uint8_t> luma(static_cast<size_t>(lumaStride) * height, 7);
        std::vector<uint8_t> chroma(
            static_cast<size_t>(chromaStride) * chromaHeight, 7);
        ASSERT_TRUE(phConvertRgb10a2ToP010(
            words.data(), width * 4, luma.data(), lumaStride, chroma.data(),
            chromaStride, width, height, encoding));
        const auto channels = [&](int x, int y) {
          uint32_t word;
          std::memcpy(
              &word,
              words.data() +
                  (static_cast<size_t>(std::min(y, height - 1)) * width +
                   std::min(x, width - 1)) *
                      4,
              4);
          return std::array<double, 3>{(word & 0x3ff) * 255.0 / 1023.0,
                                       (word >> 10 & 0x3ff) * 255.0 / 1023.0,
                                       (word >> 20 & 0x3ff) * 255.0 / 1023.0};
        };
        const auto sampleAt = [](const uint8_t *at) {
          uint16_t value;
          std::memcpy(&value, at, 2);
          return value;
        };
        const auto inRange = [](int value) {
          return std::clamp(value, 0, 1023);
        };
        const std::string size =
            std::format("{}, {}x{}", nameOf(encoding), width, height);
        for (int y = 0; y < height; ++y) {
          const uint8_t *row =
              luma.data() + static_cast<size_t>(y) * lumaStride;
          for (int x = 0; x < width; ++x) {
            const auto rgb = channels(x, y);
            const int expected =
                inRange(encodeReference10(rgb[0], rgb[1], rgb[2], encoding)[0]);
            const uint16_t sample = sampleAt(row + x * 2);
            ASSERT_EQ(sample & 0x3f, 0) << size << ": luma " << x << "," << y;
            ASSERT_LE(std::abs((sample >> 6) - expected), 1)
                << size << ": luma " << x << "," << y;
          }
          for (int pad = width * 2; pad < lumaStride; ++pad)
            ASSERT_EQ(row[pad], 7) << size << ": luma padding";
        }
        for (int cy = 0; cy < chromaHeight; ++cy) {
          const uint8_t *row =
              chroma.data() + static_cast<size_t>(cy) * chromaStride;
          for (int cx = 0; cx < chromaWidth; ++cx) {
            std::array<double, 3> sum{};
            for (int i = 0; i < 4; ++i) {
              const auto rgb = channels(cx * 2 + (i & 1), cy * 2 + (i >> 1));
              for (int c = 0; c < 3; ++c)
                sum[c] += rgb[c] / 4.0;
            }
            const auto expected =
                encodeReference10(sum[0], sum[1], sum[2], encoding);
            const uint16_t cb = sampleAt(row + cx * 4);
            const uint16_t cr = sampleAt(row + cx * 4 + 2);
            ASSERT_EQ(cb & 0x3f, 0) << size << ": Cb " << cx << "," << cy;
            ASSERT_LE(std::abs((cb >> 6) - inRange(expected[1])), 1)
                << size << ": Cb " << cx << "," << cy;
            ASSERT_LE(std::abs((cr >> 6) - inRange(expected[2])), 1)
                << size << ": Cr " << cx << "," << cy;
          }
          for (int pad = chromaWidth * 4; pad < chromaStride; ++pad)
            ASSERT_EQ(row[pad], 7) << size << ": chroma padding";
        }
      }
  uint8_t pixel[4] = {}, out[4] = {};
  EXPECT_FALSE(phConvertRgb10a2ToP010(pixel, 4, out, 1, out, 4, 1, 1, {}))
      << "a luma row shorter than the picture";
}

// Ten bits are worked out, not eight shifted up: the grey one step above
// black is luma 67 (64 + 876/255), where 8 bits' 17 shifted is 68, and the
// next 71, not 72.
TEST(PhYuvConversionTest, V210KeepsTenBitsOfPrecision) {
  constexpr int kWidth = 6;
  for (const auto &[level, luma] : {std::pair{0, 64}, std::pair{1, 67},
                                    std::pair{2, 71}, std::pair{255, 940}}) {
    std::vector<uint8_t> bgra(kWidth * 4, static_cast<uint8_t>(level));
    std::vector<uint8_t> v210(16);
    ASSERT_TRUE(phConvertBgraToV210(bgra.data(), kWidth * 4, v210.data(), 16,
                                    kWidth, 1, kBt709));
    const std::vector<int> samples = unpackV210(v210.data(), 1);
    for (int pixel = 0; pixel < kWidth; ++pixel)
      EXPECT_EQ(samples[pixel * 2 + 1], luma)
          << "grey " << level << ", pixel " << pixel;
    EXPECT_EQ(samples[0], 512) << "grey " << level << "'s Cb";
    EXPECT_EQ(samples[2], 512) << "grey " << level << "'s Cr";
  }
}

// The kernels promise the plain loop's bytes on every set, not only
// agreement within a step.
TEST_F(PhYuvConversionOnEachSet, EverySetGivesTheSameBytes) {
  constexpr int kWidth = 1001;
  const std::vector<uint8_t> uyvy =
      noise(static_cast<size_t>(kWidth + 1) * 2, 3);
  const std::vector<uint8_t> bgra = noise(static_cast<size_t>(kWidth) * 4, 4);
  constexpr int kV210Stride = (kWidth + 5) / 6 * 16;
  for (const PhYuvEncoding &encoding : kEveryEncoding) {
    ASSERT_TRUE(phSimdUseTarget("scalar"));
    std::vector<uint8_t> plainBgra(bgra.size()), plainUyvy(uyvy.size()),
        plainV210(kV210Stride);
    ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), (kWidth + 1) * 2,
                                    plainBgra.data(), kWidth * 4, kWidth, 1,
                                    encoding));
    ASSERT_TRUE(phConvertBgraToUyvy(bgra.data(), kWidth * 4, plainUyvy.data(),
                                    (kWidth + 1) * 2, kWidth, 1, encoding));
    ASSERT_TRUE(phConvertBgraToV210(bgra.data(), kWidth * 4, plainV210.data(),
                                    kV210Stride, kWidth, 1, encoding));
    for (const std::string &target : phSimdTargets()) {
      ASSERT_TRUE(phSimdUseTarget(target));
      std::vector<uint8_t> simdBgra(bgra.size()), simdUyvy(uyvy.size()),
          simdV210(kV210Stride);
      ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), (kWidth + 1) * 2,
                                      simdBgra.data(), kWidth * 4, kWidth, 1,
                                      encoding));
      ASSERT_TRUE(phConvertBgraToUyvy(bgra.data(), kWidth * 4, simdUyvy.data(),
                                      (kWidth + 1) * 2, kWidth, 1, encoding));
      ASSERT_TRUE(phConvertBgraToV210(bgra.data(), kWidth * 4, simdV210.data(),
                                      kV210Stride, kWidth, 1, encoding));
      EXPECT_EQ(plainBgra, simdBgra) << target << ", " << nameOf(encoding);
      EXPECT_EQ(plainUyvy, simdUyvy) << target << ", " << nameOf(encoding);
      EXPECT_EQ(plainV210, simdV210) << target << ", " << nameOf(encoding);
    }
  }
}

TEST(PhYuvConversionTest, BgraBecomesUyvyAndComesBack) {
  constexpr int kWidth = 64, kHeight = 2;
  // One colour throughout, so 4:2:2's shared chroma loses nothing.
  const std::array<uint8_t, 4> colour = {40, 160, 220, 255}; // B, G, R, A
  std::vector<uint8_t> bgra(kWidth * kHeight * 4);
  for (size_t i = 0; i < bgra.size(); ++i)
    bgra[i] = colour[i % 4];

  for (const PhYuvEncoding &encoding : kEveryEncoding) {
    std::vector<uint8_t> uyvy(kWidth * kHeight * 2);
    ASSERT_TRUE(phConvertBgraToUyvy(bgra.data(), kWidth * 4, uyvy.data(),
                                    kWidth * 2, kWidth, kHeight, encoding));
    std::vector<uint8_t> back(bgra.size());
    ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kWidth * 2, back.data(),
                                    kWidth * 4, kWidth, kHeight, encoding));
    // 8-bit samples lose a little each way.
    for (int channel = 0; channel < 3; ++channel)
      EXPECT_LE(std::abs(back[channel] - colour[channel]), 3)
          << nameOf(encoding) << " channel " << channel << ": "
          << static_cast<int>(back[channel]);
  }

  // Black lands on video range's foot.
  std::vector<uint8_t> black(kWidth * kHeight * 4, 0);
  for (size_t i = 3; i < black.size(); i += 4)
    black[i] = 255;
  std::vector<uint8_t> uyvy(kWidth * kHeight * 2);
  ASSERT_TRUE(phConvertBgraToUyvy(black.data(), kWidth * 4, uyvy.data(),
                                  kWidth * 2, kWidth, kHeight, kBt709));
  EXPECT_EQ(uyvy[0], 128);
  EXPECT_EQ(uyvy[1], 16);
  EXPECT_EQ(uyvy[2], 128);
}

// DeckLink's ARGB is A, R, G, B in memory; the engine's BGRA8 is B, G, R, A.
TEST(PhYuvConversionTest, ArgbIsReorderedToBgra) {
  constexpr int kWidth = 8, kHeight = 2;
  std::vector<uint8_t> argb(kWidth * kHeight * 4);
  for (size_t i = 0; i < argb.size(); i += 4) {
    argb[i + 0] = 200; // A
    argb[i + 1] = 10;  // R
    argb[i + 2] = 20;  // G
    argb[i + 3] = 30;  // B
  }
  std::vector<uint8_t> bgra(argb.size());
  ASSERT_TRUE(phConvertArgbToBgra(argb.data(), kWidth * 4, bgra.data(),
                                  kWidth * 4, kWidth, kHeight));
  for (size_t i = 0; i < bgra.size(); i += 4) {
    EXPECT_EQ(bgra[i + 0], 30);
    EXPECT_EQ(bgra[i + 1], 20);
    EXPECT_EQ(bgra[i + 2], 10);
    EXPECT_EQ(bgra[i + 3], 200);
  }
}

// A card's rows are padded: the stride is followed on both sides, and what
// lies past a row's pixels is left alone.
TEST(PhYuvConversionTest, StridesPadRows) {
  constexpr int kWidth = 22, kHeight = 3;
  constexpr int kSourceStride = kWidth * 2 + 20;
  constexpr int kDestinationStride = kWidth * 4 + 12;
  const std::vector<uint8_t> uyvy =
      uyvyOf(kWidth, kHeight, kSourceStride, 235, 128, 128);
  std::vector<uint8_t> bgra(static_cast<size_t>(kDestinationStride) * kHeight,
                            7);
  ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kSourceStride, bgra.data(),
                                  kDestinationStride, kWidth, kHeight, kBt709));
  for (int row = 0; row < kHeight; ++row) {
    const uint8_t *line = bgra.data() + row * kDestinationStride;
    expectNear(line[0], 255, "first pixel");
    expectNear(line[(kWidth - 1) * 4], 255, "last pixel");
    for (int pad = kWidth * 4; pad < kDestinationStride; ++pad)
      EXPECT_EQ(line[pad], 7) << "row " << row << " padding byte " << pad;
  }
}

TEST(PhYuvConversionTest, RefusesWhatIsNoPicture) {
  std::vector<uint8_t> source(64 * 4, 0);
  std::vector<uint8_t> destination(64 * 4, 7);
  const auto untouched = [&] {
    for (uint8_t byte : destination)
      if (byte != 7)
        return false;
    return true;
  };

  EXPECT_FALSE(
      phConvertUyvyToBgra(nullptr, 16, destination.data(), 32, 8, 1, kBt709));
  EXPECT_FALSE(
      phConvertUyvyToBgra(source.data(), 16, nullptr, 32, 8, 1, kBt709));
  EXPECT_FALSE(phConvertUyvyToBgra(source.data(), 16, destination.data(), 32, 0,
                                   1, kBt709));
  EXPECT_FALSE(phConvertUyvyToBgra(source.data(), 16, destination.data(), 32, 8,
                                   0, kBt709));
  // A stride shorter than a row of 8 pixels, on either side.
  EXPECT_FALSE(phConvertUyvyToBgra(source.data(), 15, destination.data(), 32, 8,
                                   1, kBt709));
  EXPECT_FALSE(phConvertBgraToUyvy(source.data(), 32, destination.data(), 15, 8,
                                   1, kBt709));
  // Eight pixels of v210 are two whole groups: 32 bytes.
  EXPECT_FALSE(phConvertBgraToV210(source.data(), 32, destination.data(), 31, 8,
                                   1, kBt709));
  EXPECT_FALSE(
      phConvertArgbToBgra(source.data(), 31, destination.data(), 32, 8, 1));
  EXPECT_TRUE(untouched());
}
