#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"

// A colour correction for a picture: the handful of controls a video mixer or
// a projector's own menu offers.
//
// Applied to display-encoded values, as those tools do -- a 2D canvas holds
// encoded RGBA8 and nothing in it is linearised, so "contrast" here means what
// it means on a monitor's front panel.
//
// The order is fixed, and it is written once, in matrix():
//   gain -> brightness -> contrast -> saturation -> hue   (all affine in RGB)
//   -> clamp to 0..1 -> gamma
// Everything before the clamp folds into one 3x4 matrix, so the shader and
// apply() share the arithmetic that could otherwise drift: both do
// pow(saturate(M * rgb + offset), 1 / gamma) and nothing else.
struct PH_API PhColorAdjust {
  float brightness = 0.0f;              // added to every channel; -1..1
  float contrast = 1.0f;                // scale about mid grey (0.5)
  float saturation = 1.0f;              // 0 = grey, 1 = unchanged
  float hue = 0.0f;                     // degrees, rotated about the grey axis
  float gamma = 1.0f;                   // above 1 lifts the mid tones
  PhColor gain{1.0f, 1.0f, 1.0f, 1.0f}; // per channel; alpha is not used

  bool isIdentity() const;

  // out.rgb = rows * (r, g, b, 1). Row-major: rows[channel][0..2] are the
  // coefficients, rows[channel][3] the offset.
  struct Matrix {
    float rows[3][4];
  };
  Matrix matrix() const;

  // 1 / gamma, kept away from zero.
  float gammaExponent() const;

  // The CPU form of what the shader does to a straight colour. Alpha passes
  // through.
  PhColor apply(const PhColor &color) const;
};
