#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhTextureResource;

// The scene's surroundings: what is behind the geometry, and what light arrives
// from every direction that no light source accounts for.
//
// One per scene, like Godot's WorldEnvironment. The first one found in document
// order wins; the transform is ignored, since an environment is infinitely far
// away and has nowhere to be.
//
// Any PhTextureResource works as the source, which is the point of keeping
// every layout two-dimensional: an image, a video, a webcam, or a camera's
// render target all qualify, so a scene can be lit by a live feed.
class PH_API PhEnvironmentComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEnvironmentComponent3d();
  ~PhEnvironmentComponent3d() override;

  PhEnvironmentComponent3d(const PhEnvironmentComponent3d &) = delete;
  PhEnvironmentComponent3d &
  operator=(const PhEnvironmentComponent3d &) = delete;

  void setTexture(PhRef<PhTextureResource> texture);
  PhRef<PhTextureResource> texture() const;

  // How a direction maps into the source image.
  void setLayout(PhEnvironmentLayout layout);
  PhEnvironmentLayout layout() const;

  // What an intensity of 1 is. Relative: as bright in every camera. Nit: so
  // many candela per square metre where the picture has 1, through the camera's
  // exposure (PhCameraComponent3d), as a light with a unit.
  enum class EnvironmentUnit { Relative, Nit };
  void setUnit(EnvironmentUnit unit);
  EnvironmentUnit unit() const;

  // Multiplies the environment everywhere: background, ambient and reflections.
  void setIntensity(float intensity);
  float intensity() const;
  void setTint(const PhColor &tint);
  PhColor tint() const;

  // Rotation about the world up axis, in degrees. A sky is rarely authored
  // facing the way the scene wants it.
  void setRotation(float degrees);
  float rotation() const;

  // Draw the environment behind the geometry. Off leaves the clear colour
  // showing while the environment still lights the scene -- what a product
  // shot on a plain background wants.
  void setShowBackground(bool show);
  bool showBackground() const;

  // How this scene's light is fitted into the display range. Not a property of
  // whoever is looking: a scene is authored to look a certain way, and the
  // viewport, a render texture and an output all have to agree about it.
  void setToneMapping(PhToneMapping mode);
  PhToneMapping toneMapping() const;

  void setExposure(float exposure);
  float exposure() const;

  // Scales the environment's contribution to surface lighting, independently of
  // how bright it is drawn as a backdrop.
  void setLightingIntensity(float intensity);
  float lightingIntensity() const;

  // Resolve this environment for a frame. Returns false when it cannot
  // contribute (no texture, or nothing resident on the GPU yet).
  bool getRenderData(PhEnvironmentRenderData &out) const;

  // Prefiltered irradiance and reflection maps derived from the source. Owned
  // here so they follow the component's lifetime.
  PhEnvironmentMap &map();

  // A camera, a video or a webcam as the source means a different image every
  // frame, which the runtime has to keep rendering for.
  bool hasLiveContent() const override;

protected:
  // onLoad, not onStart/onEnable: an environment has to be resident whenever
  // the scene is open, and an editor scene is loaded but stopped. Activating
  // the reference is what makes the texture upload itself to the GPU.
  void onLoad() override;
  void onUnload() override;
};
