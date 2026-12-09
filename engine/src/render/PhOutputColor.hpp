#pragma once

#include "core/PhImage.hpp"

#include <cstdint>

// What an output's signal carries: SDR as a canvas has always been sent, or
// HDR on BT.2100's terms -- BT.2020 primaries with PQ or HLG. Chosen per output
// device (PhOutputResource::outputColor), whatever the scenes it shows draw in:
// the compositor encodes every layer for it (an SDR canvas's white lands on
// HDR's reference white, 203 cd/m2, as BT.2408 places graphics), and the
// target configures its surface and its signal's metadata to match.
enum class PhOutputColor : uint8_t {
  Sdr,
  Pq,  // HDR10: BT.2020, SMPTE ST 2084
  Hlg, // BT.2020, ARIB STD-B67
};

// The signal an output of `color` carries.
inline PhColorSpace phOutputColorSpace(PhOutputColor color) {
  switch (color) {
  case PhOutputColor::Pq:
    return {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
  case PhOutputColor::Hlg:
    return {PhColorPrimaries::BT2020, PhColorTransfer::Hlg};
  default:
    return {};
  }
}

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
// ignore it.
struct PhHdrMetadata {
  PhHdrMasteringDisplay masteringDisplay = PhHdrMasteringDisplay::Bt2020;
  float maxMasteringLuminance = 1000.0f;  // cd/m2
  float minMasteringLuminance = 0.0001f;  // cd/m2
  float maxContentLightLevel = 0.0f;      // MaxCLL, cd/m2; 0 = not known
  float maxFrameAverageLightLevel = 0.0f; // MaxFALL, cd/m2; 0 = not known

  bool operator==(const PhHdrMetadata &) const = default;
};
