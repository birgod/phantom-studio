#include "simd/PhSimd.hpp"

#include "simd/PhSimdBlend.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Runs every case on each instruction set this machine has, then puts the
// best back.
struct EachTarget : ::testing::Test {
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

// The definition, written out again: what PhImageOps::blend does to a pixel.
float unit(uint8_t v) { return static_cast<float>(v) * (1.0f / 255.0f); }
uint8_t byte(float v) {
  return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}
void blendReference(uint8_t *d, const uint8_t *o, size_t pixels,
                    PhSimdBlendMode mode, float opacity) {
  for (size_t i = 0; i < pixels; ++i, d += 4, o += 4) {
    const float a = unit(o[3]) * opacity;
    for (int c = 0; c < 3; ++c) {
      const float bc = unit(d[c]), oc = unit(o[c]);
      float blended = oc;
      if (mode == PhSimdBlendMode::Add)
        blended = std::min(1.0f, bc + oc);
      else if (mode == PhSimdBlendMode::Multiply)
        blended = bc * oc;
      else if (mode == PhSimdBlendMode::Screen)
        blended = 1.0f - (1.0f - bc) * (1.0f - oc);
      d[c] = byte(blended * a + bc * (1.0f - a));
    }
    d[3] = byte(a + unit(d[3]) * (1.0f - a));
  }
}

} // namespace

TEST_F(EachTarget, TheBestIsOneOfThoseListed) {
  const std::vector<std::string> targets = phSimdTargets();
  ASSERT_GE(targets.size(), 2u);
  EXPECT_EQ(targets.back(), "scalar");
  EXPECT_EQ(phSimdTarget(), targets.front());
  EXPECT_TRUE(phSimdEnabled());
  EXPECT_FALSE(phSimdUseTarget("NoSuchSet"));
  for (const std::string &target : targets) {
    ASSERT_TRUE(phSimdUseTarget(target)) << target;
    EXPECT_EQ(phSimdTarget(), target);
    EXPECT_EQ(phSimdEnabled(), target != "scalar");
  }
  phSimdUseTarget("");
  EXPECT_EQ(phSimdTarget(), targets.front());
}

TEST_F(EachTarget, BlendGivesTheSameBytesOnEverySet) {
  uint32_t seed = 1;
  for (const std::string &target : phSimdTargets()) {
    ASSERT_TRUE(phSimdUseTarget(target));
    for (PhSimdBlendMode mode :
         {PhSimdBlendMode::Normal, PhSimdBlendMode::Add,
          PhSimdBlendMode::Multiply, PhSimdBlendMode::Screen})
      for (float opacity : {0.0f, 0.37f, 1.0f})
        // Fewer than a vector, a vector's worth and a ragged end.
        for (size_t pixels : {size_t{0}, size_t{1}, size_t{3}, size_t{16},
                              size_t{17}, size_t{1000}}) {
          const std::vector<uint8_t> over = noise(pixels * 4, ++seed);
          std::vector<uint8_t> expected = noise(pixels * 4, ++seed);
          std::vector<uint8_t> actual = expected;
          blendReference(expected.data(), over.data(), pixels, mode, opacity);
          phSimdBlendRgba8(actual.data(), over.data(), pixels, mode, opacity);
          ASSERT_EQ(expected, actual)
              << std::format("{}, mode {}, opacity {}, {} pixels", target,
                             int(mode), opacity, pixels);
        }
  }
}

// Every byte value of every channel, against every alpha: the whole of what a
// pixel can be, for the set this machine picks and the plain loop.
TEST_F(EachTarget, BlendAgreesForEveryValue) {
  std::vector<uint8_t> over(256 * 256 * 4), base(256 * 256 * 4);
  for (int v = 0; v < 256; ++v)
    for (int a = 0; a < 256; ++a) {
      uint8_t *o = &over[(v * 256 + a) * 4];
      uint8_t *b = &base[(v * 256 + a) * 4];
      o[0] = static_cast<uint8_t>(v);
      o[1] = static_cast<uint8_t>(255 - v);
      o[2] = static_cast<uint8_t>(a);
      o[3] = static_cast<uint8_t>(a);
      b[0] = static_cast<uint8_t>(a);
      b[1] = static_cast<uint8_t>(v);
      b[2] = static_cast<uint8_t>(v ^ a);
      b[3] = static_cast<uint8_t>(255 - a);
    }
  for (const std::string &target : phSimdTargets()) {
    ASSERT_TRUE(phSimdUseTarget(target));
    for (PhSimdBlendMode mode :
         {PhSimdBlendMode::Normal, PhSimdBlendMode::Screen}) {
      std::vector<uint8_t> expected = base, actual = base;
      blendReference(expected.data(), over.data(), 256 * 256, mode, 0.8f);
      phSimdBlendRgba8(actual.data(), over.data(), 256 * 256, mode, 0.8f);
      ASSERT_EQ(expected, actual) << target << ", mode " << int(mode);
    }
  }
}
