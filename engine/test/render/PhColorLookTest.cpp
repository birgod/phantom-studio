#include <render/PhColorLook.hpp>
#include <render/PhColorLut.hpp>

#include <cmath>
#include <string>

#include <gtest/gtest.h>

// What a colourist's controls do to a colour, and that the table they are baked
// into does the same. That a scene is drawn with it is
// PhPostEffectsRenderTest's.
namespace {

void expectColor(const PhColor &actual, const PhColor &expected, float within,
                 const std::string &what) {
  EXPECT_NEAR(actual.r, expected.r, within) << what;
  EXPECT_NEAR(actual.g, expected.g, within) << what;
  EXPECT_NEAR(actual.b, expected.b, within) << what;
}

const PhColor kColors[] = {{0.0f, 0.0f, 0.0f},    {1.0f, 1.0f, 1.0f},
                           {0.2f, 0.55f, 0.9f},   {0.8f, 0.3f, 0.1f},
                           {0.07f, 0.02f, 0.13f}, {0.46f, 0.46f, 0.46f}};

} // namespace

TEST(PhColorLook, DefaultsChangeNothing) {
  const PhColorLook look;
  EXPECT_TRUE(look.isIdentity());
  for (const PhColor &color : kColors)
    expectColor(look.apply(color), color, 1e-6f, "as it was");
  EXPECT_FLOAT_EQ(look.apply({0.1f, 0.2f, 0.3f, 0.4f}).a, 0.4f);
}

TEST(PhColorLook, TheWhiteBalanceTurnsAGreyAndKeepsItsBrightness) {
  const PhColor grey(0.5f, 0.5f, 0.5f);
  const auto luma = [](const PhColor &c) {
    return 0.2126f * std::pow(c.r, 2.2f) + 0.7152f * std::pow(c.g, 2.2f) +
           0.0722f * std::pow(c.b, 2.2f);
  };
  PhColorLook look;
  look.temperature = 0.5f;
  const PhColor warm = look.apply(grey);
  EXPECT_GT(warm.r, warm.b + 0.1f);
  EXPECT_NEAR(luma(warm), luma(grey), 0.02f);
  look.temperature = -0.5f;
  const PhColor cold = look.apply(grey);
  EXPECT_GT(cold.b, cold.r + 0.03f);
  look.temperature = 0.0f;
  look.tint = 0.5f;
  const PhColor purple = look.apply(grey);
  EXPECT_LT(purple.g, std::min(purple.r, purple.b));
  look.tint = -0.5f;
  const PhColor green = look.apply(grey);
  EXPECT_GT(green.g, std::max(green.r, green.b));
}

// It is of light: half of each of two channels is not half of their signals.
TEST(PhColorLook, TheMixerIsOfLight) {
  PhColorLook look;
  look.mixerRed = {0.0f, 0.0f, 1.0f};
  look.mixerBlue = {1.0f, 0.0f, 0.0f};
  expectColor(look.apply({0.8f, 0.5f, 0.2f}), {0.2f, 0.5f, 0.8f}, 1e-4f,
              "red and blue the other way round");
  look = {};
  look.mixerGreen = {0.5f, 0.0f, 0.5f};
  const float half =
      std::pow((std::pow(0.8f, 2.2f) + std::pow(0.2f, 2.2f)) / 2.0f, 1 / 2.2f);
  expectColor(look.apply({0.8f, 0.5f, 0.2f}), {0.8f, half, 0.2f}, 1e-4f,
              "green of the others");
}

TEST(PhColorLook, ShadowsMidtonesAndHighlightsAreApart) {
  const PhColor dark(0.02f, 0.02f, 0.02f), middle(0.45f, 0.45f, 0.45f),
      bright(0.98f, 0.98f, 0.98f);
  PhColorLook look;
  look.shadows = {3.0f, 1.0f, 1.0f};
  EXPECT_GT(look.apply(dark).r, 0.055f);
  expectColor(look.apply(middle), middle, 1e-5f, "no shadow");
  look = {};
  look.midtones = {1.0f, 1.5f, 1.0f};
  EXPECT_NEAR(look.apply(middle).g, 0.675f, 1e-4f);
  EXPECT_NEAR(look.apply(dark).g, 0.02f, 1e-3f);
  look = {};
  look.highlights = {1.0f, 1.0f, 0.5f};
  EXPECT_NEAR(look.apply(bright).b, 0.49f, 0.01f);
  expectColor(look.apply(middle), middle, 1e-5f, "no highlight");
}

TEST(PhColorLook, TheDecisionListIsTheAscs) {
  PhColorLook look;
  look.slope = {1.2f, 0.9f, 1.0f};
  look.offset = {0.05f, -0.1f, 0.0f};
  look.power = {0.8f, 1.5f, 2.0f};
  expectColor(look.apply({0.4f, 0.6f, 0.5f}),
              {std::pow(0.4f * 1.2f + 0.05f, 0.8f),
               std::pow(0.6f * 0.9f - 0.1f, 1.5f), 0.25f},
              1e-5f, "slope, offset, power");
  EXPECT_EQ(look.apply({0.0f, 0.05f, 0.0f}).g, 0.0f) << "below nothing";
}

TEST(PhColorLook, VibranceIsForWhatHasLittleColour) {
  PhColorLook look;
  look.vibrance = 2.0f;
  expectColor(look.apply({0.4f, 0.4f, 0.4f}), {0.4f, 0.4f, 0.4f}, 1e-5f,
              "a grey has none");
  const auto gain = [&](const PhColor &color) {
    const auto spread = [](const PhColor &c) {
      return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b});
    };
    return spread(look.apply(color)) / spread(color);
  };
  EXPECT_GT(gain({0.4f, 0.4f, 0.5f}), 1.6f);
  EXPECT_LT(gain({0.05f, 0.05f, 0.5f}), 1.2f);
  EXPECT_LT(gain({0.5f, 0.4f, 0.4f}), gain({0.4f, 0.4f, 0.5f}))
      << "a red, and so skin, is left more as it is";
}

TEST(PhColorLook, TheCurveMeetsAtItsPoint) {
  PhColorLook look;
  look.shadowGamma = {2.0f, 1.0f, 1.0f};
  look.midPoint = {0.5f, 0.5f, 0.5f};
  look.highlightScale = {1.0f, 0.5f, 1.0f};
  expectColor(look.apply({0.25f, 0.25f, 0.25f}), {0.125f, 0.25f, 0.25f}, 1e-5f,
              "below");
  expectColor(look.apply({0.5f, 0.5f, 0.5f}), {0.5f, 0.5f, 0.5f}, 1e-5f,
              "at it");
  expectColor(look.apply({0.9f, 0.9f, 0.9f}), {0.9f, 0.7f, 0.9f}, 1e-5f,
              "above");
}

// By night a poppy is black before its leaves are.
TEST(PhColorLook, NightTakesTheRedsFirst) {
  PhColorLook look;
  look.nightAdaptation = 1.0f;
  const PhColor grey = look.apply({0.1f, 0.1f, 0.1f});
  EXPECT_GT(grey.b, grey.r + 0.01f);
  const auto gain = [&](const PhColor &color) {
    const PhColor out = look.apply(color);
    return (out.r + out.g + out.b) / (color.r + color.g + color.b);
  };
  EXPECT_LT(gain({0.12f, 0.0f, 0.0f}), gain({0.0f, 0.0f, 0.12f}));
}

TEST(PhColorLook, TheTableDoesTheSame) {
  PhColorLook look;
  look.nightAdaptation = 0.3f;
  look.temperature = 0.2f;
  look.mixerRed = {0.9f, 0.1f, 0.0f};
  look.highlights = {1.0f, 0.95f, 0.8f};
  look.power = {1.1f, 1.0f, 0.95f};
  look.vibrance = 1.3f;
  const PhColorLut table = look.bake();
  ASSERT_TRUE(table.isValid());
  for (const PhColor &color : kColors)
    expectColor(table.sample(color), look.apply(color), 0.012f, "baked");

  // With one after it, by half.
  PhColorLut inverted = PhColorLut::identity(17);
  for (int b = 0; b < 17; ++b)
    for (int g = 0; g < 17; ++g)
      for (int r = 0; r < 17; ++r)
        inverted.setEntry(
            r, g, b, {1.0f - r / 16.0f, 1.0f - g / 16.0f, 1.0f - b / 16.0f});
  const PhColorLut all = look.bake(&inverted, 1.0f);
  const PhColorLut half = look.bake(&inverted, 0.5f);
  for (const PhColor &color : kColors) {
    const PhColor out = look.apply(color);
    expectColor(all.sample(color), {1.0f - out.r, 1.0f - out.g, 1.0f - out.b},
                0.012f, "and turned over");
    expectColor(half.sample(color), {0.5f, 0.5f, 0.5f}, 0.012f, "half way");
  }
}
