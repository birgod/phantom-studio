#include "core/PhYuvConversion.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Within one step: the conversions are fixed point, and SIMD and the plain
// path round alike only to that.
void expectNear(uint8_t actual, int expected, const char *what) {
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

// Video range BT.601: Y 16 is black, 235 white, and Cb = Cr = 128 grey.
TEST(PhYuvConversionTest, UyvyBecomesBgraAtVideoRange) {
  constexpr int kWidth = 64, kHeight = 2;
  for (const auto &[y, level] : {std::pair{16, 0}, std::pair{235, 255}}) {
    const std::vector<uint8_t> uyvy =
        uyvyOf(kWidth, kHeight, kWidth * 2, static_cast<uint8_t>(y), 128, 128);
    std::vector<uint8_t> bgra(kWidth * kHeight * 4, 7);
    ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kWidth * 2, bgra.data(),
                                    kWidth * 4, kWidth, kHeight));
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
                                  kWidth * 4, kWidth, kHeight));
  EXPECT_GT(bgra[2], 240) << "red";
  EXPECT_LT(bgra[1], 16) << "green";
  EXPECT_LT(bgra[0], 16) << "blue";
}

TEST(PhYuvConversionTest, BgraBecomesUyvyAndComesBack) {
  constexpr int kWidth = 64, kHeight = 2;
  // One colour throughout, so 4:2:2's shared chroma loses nothing.
  const std::array<uint8_t, 4> colour = {40, 160, 220, 255}; // B, G, R, A
  std::vector<uint8_t> bgra(kWidth * kHeight * 4);
  for (size_t i = 0; i < bgra.size(); ++i)
    bgra[i] = colour[i % 4];

  std::vector<uint8_t> uyvy(kWidth * kHeight * 2);
  ASSERT_TRUE(phConvertBgraToUyvy(bgra.data(), kWidth * 4, uyvy.data(),
                                  kWidth * 2, kWidth, kHeight));
  // Luma stays inside video range.
  EXPECT_GE(uyvy[1], 16);
  EXPECT_LE(uyvy[1], 235);

  std::vector<uint8_t> back(bgra.size());
  ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kWidth * 2, back.data(),
                                  kWidth * 4, kWidth, kHeight));
  // 8-bit video range loses a little each way.
  for (int channel = 0; channel < 3; ++channel)
    EXPECT_LE(std::abs(back[channel] - colour[channel]), 4)
        << "channel " << channel << ": " << static_cast<int>(back[channel]);

  // Black and white land on video range's ends.
  std::vector<uint8_t> black(kWidth * kHeight * 4, 0);
  for (size_t i = 3; i < black.size(); i += 4)
    black[i] = 255;
  ASSERT_TRUE(phConvertBgraToUyvy(black.data(), kWidth * 4, uyvy.data(),
                                  kWidth * 2, kWidth, kHeight));
  expectNear(uyvy[0], 128, "Cb");
  expectNear(uyvy[1], 16, "Y");
  expectNear(uyvy[2], 128, "Cr");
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
  constexpr int kWidth = 6, kHeight = 3;
  constexpr int kSourceStride = kWidth * 2 + 20;
  constexpr int kDestinationStride = kWidth * 4 + 12;
  const std::vector<uint8_t> uyvy =
      uyvyOf(kWidth, kHeight, kSourceStride, 235, 128, 128);
  std::vector<uint8_t> bgra(static_cast<size_t>(kDestinationStride) * kHeight,
                            7);
  ASSERT_TRUE(phConvertUyvyToBgra(uyvy.data(), kSourceStride, bgra.data(),
                                  kDestinationStride, kWidth, kHeight));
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

  EXPECT_FALSE(phConvertUyvyToBgra(nullptr, 16, destination.data(), 32, 8, 1));
  EXPECT_FALSE(phConvertUyvyToBgra(source.data(), 16, nullptr, 32, 8, 1));
  EXPECT_FALSE(
      phConvertUyvyToBgra(source.data(), 16, destination.data(), 32, 0, 1));
  EXPECT_FALSE(
      phConvertUyvyToBgra(source.data(), 16, destination.data(), 32, 8, 0));
  // A stride shorter than a row of 8 pixels, on either side.
  EXPECT_FALSE(
      phConvertUyvyToBgra(source.data(), 15, destination.data(), 32, 8, 1));
  EXPECT_FALSE(
      phConvertBgraToUyvy(source.data(), 32, destination.data(), 15, 8, 1));
  EXPECT_FALSE(
      phConvertArgbToBgra(source.data(), 31, destination.data(), 32, 8, 1));
  EXPECT_TRUE(untouched());
}
