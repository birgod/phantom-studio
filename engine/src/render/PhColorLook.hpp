#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorLut.hpp"

// What a colourist does to a finished picture beyond PhColorAdjust's handful of
// controls. Each does nothing until told, and none is worked out for a pixel:
// all of them go into one table (bake), which is looked up as any other is.
//
// The first three are of light and work on the picture's, decoded; the rest on
// its signal, where equal steps are equal to the eye. In this order:
//   night -> white balance -> mixer
//   -> shadows, midtones, highlights -> slope, offset, power -> vibrance
//   -> curve -> clamp to 0..1
struct PH_API PhColorLook {
  // How much one sees as in the dark: paler, bluer, and reds first to go. 0..1.
  float nightAdaptation = 0.0f;
  // -1 bluer to 1 warmer, and -1 greener to 1 more purple.
  float temperature = 0.0f;
  float tint = 0.0f;
  // How much of red, green and blue goes into each.
  PhVector3f mixerRed{1.0f, 0.0f, 0.0f};
  PhVector3f mixerGreen{0.0f, 1.0f, 0.0f};
  PhVector3f mixerBlue{0.0f, 0.0f, 1.0f};
  // What each part of the brightness is multiplied with. `tonalRanges`: where
  // the shadows begin and have gone over into the midtones, where those begin
  // to go over into the highlights, and have.
  PhColor shadows{1.0f, 1.0f, 1.0f, 1.0f};
  PhColor midtones{1.0f, 1.0f, 1.0f, 1.0f};
  PhColor highlights{1.0f, 1.0f, 1.0f, 1.0f};
  PhVector4f tonalRanges{0.0f, 0.333f, 0.55f, 1.0f};
  // The ASC's colour decision list: (in * slope + offset) ^ power.
  PhColor slope{1.0f, 1.0f, 1.0f, 1.0f};
  PhVector3f offset{0.0f, 0.0f, 0.0f};
  PhVector3f power{1.0f, 1.0f, 1.0f};
  // As a saturation, most where there is little: 1 is unchanged.
  float vibrance = 1.0f;
  // A curve a channel: below the point an exponent, above it a slope.
  PhVector3f shadowGamma{1.0f, 1.0f, 1.0f};
  PhVector3f midPoint{1.0f, 1.0f, 1.0f};
  PhVector3f highlightScale{1.0f, 1.0f, 1.0f};

  bool operator==(const PhColorLook &other) const;
  bool isIdentity() const { return *this == PhColorLook(); }

  // Of a straight signal; alpha passes through.
  PhColor apply(const PhColor &color) const;

  // All of it as a table, and in the same one `after` by `amount` of its
  // answer, where there is one.
  PhColorLut bake(const PhColorLut *after = nullptr, float amount = 1.0f) const;
};
