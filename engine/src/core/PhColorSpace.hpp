#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <array>

// Between a picture's signal (PhColorSpace: its primaries and transfer) and
// the light the engine works in when a scene is HDR: linear, on BT.709
// primaries, 1.0 being reference white (PhColorTransfer::Linear). The same
// formulas run in the shaders (shader/colorspace.hlsli); these are what tests
// and CPU paths use, and what the shaders are checked against.
//
// HLG is shown as on the display BT.2100 takes as its reference: 1000 cd/m2
// peak, so a system gamma of 1.2 and HLG's 75% (reference white, BT.2408) at
// 203 cd/m2. SDR's white goes to reference white as well, so graphics made for
// SDR sit in an HDR picture the way BT.2408 places them.

struct PhRgbF {
  float r = 0.0f, g = 0.0f, b = 0.0f;
};

// The display a programme was graded on, by its primaries: what SMPTE ST 2086
// describes. Most HDR is graded on a P3 monitor and carried in BT.2020.
enum class PhHdrMasteringDisplay : uint8_t {
  Bt2020,
  P3D65,
};

// A CIE 1931 xy chromaticity.
struct PhChromaticity {
  double x = 0.0;
  double y = 0.0;
};

struct PhHdrMasteringPrimaries {
  PhChromaticity red, green, blue, white;
};

inline PhHdrMasteringPrimaries
phHdrMasteringPrimaries(PhHdrMasteringDisplay display) {
  constexpr PhChromaticity d65{0.3127, 0.3290};
  if (display == PhHdrMasteringDisplay::P3D65)
    return {{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, d65};
  return {{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}, d65};
}

// What an HDR signal says of itself besides its EOTF: the mastering display
// (SMPTE ST 2086) and the content's light levels (CTA-861.3). Static -- one set
// for the show, authored on the output device -- since nothing measures the
// picture on its way out. A PQ receiver tone-maps by it; HLG receivers mostly
// ignore it. Cards send it in the signal (DeckLink, AJA's HDMI InfoFrame), a
// stream in its bitstream and container (HEVC SEI, mdcv / clli boxes).
struct PhHdrMetadata {
  PhHdrMasteringDisplay masteringDisplay = PhHdrMasteringDisplay::Bt2020;
  float maxMasteringLuminance = 1000.0f;  // cd/m2
  float minMasteringLuminance = 0.0001f;  // cd/m2
  float maxContentLightLevel = 0.0f;      // MaxCLL, cd/m2; 0 = not known
  float maxFrameAverageLightLevel = 0.0f; // MaxFALL, cd/m2; 0 = not known

  bool operator==(const PhHdrMetadata &) const = default;
};

inline constexpr float kPhReferenceWhiteNits = 203.0f;
inline constexpr float kPhHlgDisplayPeakNits = 1000.0f;

// SMPTE ST 2084: a PQ signal (0-1) to cd/m2 (0-10000), and back.
PH_API float phPqToNits(float signal);
PH_API float phNitsToPq(float nits);

// ARIB STD-B67: an HLG signal (0-1) to the scene light it encodes (0-1, the
// inverse OETF), and back (the OETF).
PH_API float phHlgToScene(float signal);
PH_API float phSceneToHlg(float scene);

// Linear RGB from one set of primaries to another (BT.2087's matrices). A
// colour one set cannot show comes out negative, not clipped.
PH_API PhRgbF phConvertPrimaries(const PhRgbF &rgb, PhColorPrimaries from,
                                 PhColorPrimaries to);

// The rows of the matrix that takes linear RGB on any primaries to the engine's
// (BT.709), white staying white: where the two differ in it, adapted as the eye
// does (Bradford). For files that say what theirs are.
PH_API std::array<float, 9>
phPrimariesToBt709(const PhHdrMasteringPrimaries &from);

// A signal's RGB as the engine's linear light, and back. Neither clips: an SDR
// signal past 1, or a colour outside the target primaries, comes through as
// such. Going to a signal, what the signal cannot carry is clamped (PQ to
// 10000 cd/m2, HLG to its display's peak, anything to no light at all).
PH_API PhRgbF phSignalToLinear(const PhRgbF &signal, const PhColorSpace &space);
PH_API PhRgbF phLinearToSignal(const PhRgbF &linear, const PhColorSpace &space);

// HDR linear light fitted into SDR's range (0-1, still linear, BT.709):
// what an HDR picture becomes for a picture made for SDR. Up to 75% of
// reference white nothing changes; above, highlights roll off towards white,
// with the slope kept where they start. Colour scales with the brightest
// channel, so hues hold; colours outside BT.709 are clipped first.
PH_API PhRgbF phToneMapToSdr(const PhRgbF &linear);
