#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Things throw the light they are lit by on each other (PhBouncedLight): in
// every picture a camera of the scene takes, but not in the editor's own view,
// nor in a panorama.
class PH_API PhBouncedLightComponent3d : public PhPostEffect3d {
public:
  void setIntensity(float intensity);
  float intensity() const { return _settings.intensity; }
  void setDistance(float metres);
  float distance() const { return _settings.distance; }
  void setThickness(float metres);
  float thickness() const { return _settings.thickness; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhBouncedLightSettings _settings;
};
