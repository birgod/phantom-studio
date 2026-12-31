#pragma once

#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhColorAdjust.hpp"

#include <memory>
#include <optional>

struct PhColorLutTable;
class PhTextureResource;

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

  // What else a lens makes of the same bright parts. None of it unless said,
  // and none in a panorama, which was seen through none.
  // Reflections between its glasses: ghosts, in a line through the picture's
  // middle, and a ring round it.
  float flare = 0.0f; // how bright, 0..1 and more
  int flareGhosts = 4;
  float flareSpacing = 0.6f; // from ghost to ghost, a share of the picture
  float flareHalo = 0.4f;    // the ring's radius, in heights; 0 is no ring
  // Rays from each bright point: a filter's, or an anamorphic lens's.
  float streaks = 0.0f;
  int streakCount = 1;       // lines through the point: each is two rays
  float streakAngle = 0.0f;  // of the first, degrees up from level
  float streakLength = 0.3f; // to where nothing is left, in heights
  // What is on its front lights up where that light goes: added as much more of
  // it as the picture is bright there.
  std::shared_ptr<PhTextureResource> dirt;
  float dirtStrength = 1.0f;

  bool usesLens() const {
    return flare > 0.0f || streaks > 0.0f || (dirt && dirtStrength > 0.0f);
  }
};

// A colour correction of the finished picture, on what is seen (the signal),
// the same as a layer's (PhColorAdjustMaterial2d).
struct PhColorGradingSettings {
  PhColorAdjust adjust;
  // Held, so a table read meanwhile does not free the texture a draw binds.
  std::shared_ptr<const PhColorLutTable> lut;
  float lutAmount = 1.0f;
};

// How the scene's light becomes the picture on a display -- what ACES calls an
// output transform -- in place of the tone mapping curve.
struct PhViewTransformSettings {
  // Looked up by light, as exposed (PhColorLutInput::Pq); its entries are a
  // picture's signal.
  std::shared_ptr<const PhColorLutTable> table;
  // What that signal is. A target of another kind gets it converted: SDR's
  // white goes to reference white, and HDR in a picture for SDR is rolled off.
  PhColorSpace output;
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

// What a lens leaves unsharp. How much follows from the lens: the camera's
// field of view and `sensorHeight` make its focal length.
struct PhDepthOfFieldSettings {
  // Metres along the view to what is sharp, unless there is a point to be.
  float distance = 5.0f;
  std::optional<PhVector3f> point; // in the world
  float aperture = 2.8f;           // the f-number: the smaller, the more blur
  float sensorHeight = 24.0f;      // millimetres
  // The furthest a point is spread, as a share of the picture's height.
  float maxBlur = 0.03f;
  // How wide a blurred point is for its height: 1 is round, and an anamorphic
  // lens's about 0.5.
  float bokehAspect = 1.0f;
  // A camera's measured lens says the distance and the aperture instead.
  bool useLens = true;
};

// What moving leaves unsharp, the camera or things before it.
struct PhMotionBlurSettings {
  // How long the shutter is open, in degrees of a frame: 360 is all of it.
  float shutterAngle = 180.0f;
  // The longest a point is drawn out, as a share of the picture's height.
  float maxBlur = 0.1f;
};

// Edges and thin lines smoothed over several pictures.
struct PhTemporalAntialiasSettings {
  // How much of the pictures before stays in each, 0..0.98.
  float steadiness = 0.93f;
};

// What surfaces mirror of what the picture itself shows.
struct PhScreenReflectionsSettings {
  // The roughest that does, 0..1; it fades out towards it.
  float maxRoughness = 0.5f;
  float distance = 30.0f; // metres: what is further away is not mirrored
  // Metres: how far back things go that are only seen from the front.
  float thickness = 0.3f;
};

// What light goes on from what it falls on, to what is by it.
struct PhBouncedLightSettings {
  float intensity = 1.0f; // 0..1: 1 is all of it
  float distance = 5.0f;  // metres: what is further away gives none
  // Metres: how far back things go that are only seen from the front.
  float thickness = 0.5f;
};

// How much of the light from all round is kept from corners and creases.
struct PhAmbientOcclusionSettings {
  // Metres: what is further than this from a point keeps nothing from it.
  float radius = 0.5f;
  // An exponent: 1 is what is there, more than it darker.
  float intensity = 1.0f;
  // How much of it the lamps' light is kept out by too, 0..1. Strictly none:
  // they have shadows. Some makes up for those that do not, or are coarse.
  float directLight = 0.25f;
  // It goes by what a surface is like, and so does the material's own
  // occlusion: light walls throw light on into a crease, and what is smooth
  // mirrors past what closes it.
  bool byMaterial = false;
};

// Highlights that do not come and go where a surface bends within a pixel.
struct PhSpecularAntialiasSettings {
  float strength = 1.0f; // 0..1
};

// What is done to a scene's picture beside drawing it. One left out costs
// nothing and changes nothing. In what order they go is not a setting: most of
// them are only right in one place. Those that go by the depth are done with
// the view (PhScene3d), the others by PhPostProcessChain.
struct PhPostEffects {
  std::optional<PhAmbientOcclusionSettings> ambientOcclusion;
  std::optional<PhScreenReflectionsSettings> reflections;
  std::optional<PhBouncedLightSettings> bounces;
  std::optional<PhTemporalAntialiasSettings> temporal;
  std::optional<PhSpecularAntialiasSettings> highlights;
  std::optional<PhDepthOfFieldSettings> depthOfField;
  std::optional<PhMotionBlurSettings> motionBlur;
  std::optional<PhBloomSettings> bloom;
  // Without one, or until its table can be bound, the chain's tone mapping.
  std::optional<PhViewTransformSettings> viewTransform;
  std::optional<PhColorGradingSettings> grading;
  std::optional<PhLensEffectsSettings> lens;
};
