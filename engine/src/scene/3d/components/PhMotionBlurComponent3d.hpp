#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Drawn out along the way a camera, or a mesh before it, moves while its
// shutter is open: in every picture a camera of the scene takes, but not in the
// editor's own view, nor in a panorama. By the scene's time, so a movie
// rendered slowly is as blurred as one played.
class PH_API PhMotionBlurComponent3d : public PhPostEffect3d {
public:
  void setShutterAngle(float degrees);
  float shutterAngle() const { return _settings.shutterAngle; }
  void setMaxBlur(float share);
  float maxBlur() const { return _settings.maxBlur; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhMotionBlurSettings _settings;
};
