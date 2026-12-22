#pragma once

#include "core/PhColor.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorAdjust.hpp"

#include <memory>
#include <optional>

struct PhColorLutTable;

// Light spilling out of what is brighter than the eye (or a lens) takes in.
struct PhBloomSettings {
  // How much of it is added: 0 none, 1 as much light again.
  float intensity = 0.5f;
  // The brightness it starts at, linear, as exposed: 1 is white.
  float threshold = 1.0f;
  // How gradually it starts, as a share of the threshold.
  float softKnee = 0.5f;
  // How far it reaches, 0..1, as a share of the picture and not in pixels: the
  // same picture at twice the size glows the same.
  float radius = 0.7f;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
};

// A colour correction of the finished picture, on what is seen (the signal),
// the same as a layer's (PhColorAdjustMaterial2d).
struct PhColorGradingSettings {
  PhColorAdjust adjust;
  // Held, so a table read meanwhile does not free the texture a draw binds.
  std::shared_ptr<const PhColorLutTable> lut;
  float lutAmount = 1.0f;
};

// What a lens and film leave on a picture.
struct PhLensEffectsSettings {
  // How dark the corners go, 0..1, and how far in from them it starts: 0 only
  // the corners, 1 from the middle on.
  float vignette = 0.0f;
  float vignetteSoftness = 0.6f;
  // How far the colours part towards the edges, 0..1.
  float chromaticAberration = 0.0f;
  float grain = 0.0f;
  // In pixels of a picture 1080 high: it is the same grain at any size.
  float grainSize = 1.5f;
  // Seconds. The same time is the same grain.
  double time = 0.0;
};

// What is done to a scene's picture after it is drawn, for PhPostProcessChain.
// One left out costs nothing and changes nothing. In what order they go is the
// chain's: most of them are only right in one place.
struct PhPostEffects {
  std::optional<PhBloomSettings> bloom;
  std::optional<PhColorGradingSettings> grading;
  std::optional<PhLensEffectsSettings> lens;
};
