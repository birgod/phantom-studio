#include <core/PhColorSpace.hpp>

#include <gtest/gtest.h>

// The transfers against the values their standards and BT.2408 give, and the
// round trips the engine relies on: a signal into linear light and back out
// is the signal it was.

namespace {

void expectRgbNear(const PhRgbF &actual, const PhRgbF &expected, float within,
                   const char *what) {
  EXPECT_NEAR(actual.r, expected.r, within) << what;
  EXPECT_NEAR(actual.g, expected.g, within) << what;
  EXPECT_NEAR(actual.b, expected.b, within) << what;
}

const PhColorSpace kSpaces[] = {
    {PhColorPrimaries::BT709, PhColorTransfer::Sdr},
    {PhColorPrimaries::BT709, PhColorTransfer::Linear},
    {PhColorPrimaries::BT2020, PhColorTransfer::Pq},
    {PhColorPrimaries::BT2020, PhColorTransfer::Hlg},
    {PhColorPrimaries::BT709, PhColorTransfer::Pq},
};

} // namespace

TEST(PhColorSpace, PqMatchesSt2084) {
  // ST 2084's anchors: 0, 100, 203, 1000 and 10000 cd/m2.
  EXPECT_NEAR(phNitsToPq(0.0f), 0.0f, 1e-6f);
  EXPECT_NEAR(phNitsToPq(100.0f), 0.5081f, 1e-4f);
  EXPECT_NEAR(phNitsToPq(203.0f), 0.5807f, 1e-4f);
  EXPECT_NEAR(phNitsToPq(1000.0f), 0.7518f, 1e-4f);
  EXPECT_NEAR(phNitsToPq(10000.0f), 1.0f, 1e-6f);
  for (const float nits : {0.01f, 1.0f, 48.0f, 203.0f, 600.0f, 4000.0f})
    EXPECT_NEAR(phPqToNits(phNitsToPq(nits)), nits, nits * 1e-4f) << nits;
}

TEST(PhColorSpace, HlgMatchesStdB67) {
  EXPECT_NEAR(phSceneToHlg(1.0f / 12.0f), 0.5f, 1e-6f); // where the curves meet
  EXPECT_NEAR(phSceneToHlg(1.0f), 1.0f, 1e-6f);
  EXPECT_NEAR(phHlgToScene(0.5f), 1.0f / 12.0f, 1e-6f);
  for (const float e : {0.0f, 0.01f, 0.05f, 0.2f, 0.6f, 1.0f})
    EXPECT_NEAR(phHlgToScene(phSceneToHlg(e)), e, 1e-5f) << e;
}

TEST(PhColorSpace, ReferenceWhiteIsWhereBt2408PutsIt) {
  // Reference white is linear 1.0: PQ's 58%, HLG's 75%, SDR's 100%.
  const PhRgbF white{1.0f, 1.0f, 1.0f};
  const PhRgbF pq =
      phLinearToSignal(white, {PhColorPrimaries::BT2020, PhColorTransfer::Pq});
  EXPECT_NEAR(pq.g, 0.5807f, 1e-3f);
  const PhRgbF hlg =
      phLinearToSignal(white, {PhColorPrimaries::BT2020, PhColorTransfer::Hlg});
  EXPECT_NEAR(hlg.r, 0.75f, 2e-3f);
  EXPECT_NEAR(hlg.g, 0.75f, 2e-3f);
  EXPECT_NEAR(hlg.b, 0.75f, 2e-3f);
  const PhRgbF sdr = phLinearToSignal(white, {});
  expectRgbNear(sdr, white, 1e-6f, "SDR white");
}

TEST(PhColorSpace, SignalsRoundTrip) {
  const PhRgbF colours[] = {{0.0f, 0.0f, 0.0f},
                            {0.5f, 0.5f, 0.5f},
                            {0.9f, 0.2f, 0.1f},
                            {0.1f, 0.6f, 0.3f},
                            {0.3f, 0.3f, 0.95f}};
  for (const PhColorSpace &space : kSpaces)
    for (const PhRgbF &signal : colours) {
      const PhRgbF back =
          phLinearToSignal(phSignalToLinear(signal, space), space);
      expectRgbNear(back, signal, 2e-4f, "round trip");
    }
}

TEST(PhColorSpace, PrimariesKeepWhiteAndInvert) {
  const PhRgbF white{1.0f, 1.0f, 1.0f};
  expectRgbNear(phConvertPrimaries(white, PhColorPrimaries::BT709,
                                   PhColorPrimaries::BT2020),
                white, 1e-4f, "white 709 -> 2020");
  expectRgbNear(phConvertPrimaries(white, PhColorPrimaries::BT2020,
                                   PhColorPrimaries::BT709),
                white, 1e-4f, "white 2020 -> 709");
  const PhRgbF red{1.0f, 0.0f, 0.0f};
  const PhRgbF inWide = phConvertPrimaries(red, PhColorPrimaries::BT709,
                                           PhColorPrimaries::BT2020);
  expectRgbNear(phConvertPrimaries(inWide, PhColorPrimaries::BT2020,
                                   PhColorPrimaries::BT709),
                red, 1e-4f, "red there and back");
  // BT.2020's red is outside BT.709: it comes out negative, not clipped.
  const PhRgbF wideRed = phConvertPrimaries(red, PhColorPrimaries::BT2020,
                                            PhColorPrimaries::BT709);
  EXPECT_GT(wideRed.r, 1.0f);
  EXPECT_LT(wideRed.g, 0.0f);
}

TEST(PhColorSpace, HlgGreyFollowsTheSystemGamma) {
  // A grey's display light is Lw E^1.2: HLG's 50% (E = 1/12) on the 1000
  // cd/m2 display is 1000 (1/12)^1.2 = 50.6 cd/m2.
  const PhRgbF linear = phSignalToLinear(
      {0.5f, 0.5f, 0.5f}, {PhColorPrimaries::BT2020, PhColorTransfer::Hlg});
  const float nits = linear.g * kPhReferenceWhiteNits;
  EXPECT_NEAR(nits, 50.6f, 0.2f);
  EXPECT_NEAR(linear.r, linear.g, 1e-5f);
  EXPECT_NEAR(linear.b, linear.g, 1e-5f);
}

TEST(PhColorSpace, ToneMapLeavesSdrAndRollsHighlightsOff) {
  // Below the knee, nothing moves.
  expectRgbNear(phToneMapToSdr({0.5f, 0.25f, 0.1f}), {0.5f, 0.25f, 0.1f}, 1e-6f,
                "below the knee");
  // Above it, brighter stays brighter but never passes white...
  float last = 0.0f;
  for (const float v : {0.8f, 1.0f, 1.5f, 2.0f, 2.5f}) {
    const PhRgbF mapped = phToneMapToSdr({v, v, v});
    EXPECT_GT(mapped.g, last) << v;
    EXPECT_LT(mapped.g, 1.0f) << v;
    last = mapped.g;
  }
  // 10000 cd/m2 is white, and no further.
  EXPECT_NEAR(phToneMapToSdr({49.0f, 49.0f, 49.0f}).g, 1.0f, 1e-6f);
  // ...and a colour keeps its hue: the channels keep their ratios.
  const PhRgbF orange = phToneMapToSdr({3.0f, 1.5f, 0.3f});
  EXPECT_NEAR(orange.g / orange.r, 0.5f, 1e-5f);
  EXPECT_NEAR(orange.b / orange.r, 0.1f, 1e-5f);
  // Outside BT.709 is clipped, not carried as a negative.
  EXPECT_EQ(phToneMapToSdr({0.5f, -0.2f, 0.1f}).g, 0.0f);
}
