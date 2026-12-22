#pragma once

#include "core/PhColor.hpp"
#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Light spilling out of what is brighter than white: a lamp, a highlight, a
// material that emits.
class PH_API PhBloomComponent3d : public PhPostEffect3d {
public:
  void setIntensity(float intensity);
  float intensity() const { return _settings.intensity; }
  void setThreshold(float threshold);
  float threshold() const { return _settings.threshold; }
  void setSoftKnee(float softKnee);
  float softKnee() const { return _settings.softKnee; }
  void setRadius(float radius);
  float radius() const { return _settings.radius; }
  void setTint(const PhColor &tint);
  PhColor tint() const { return _settings.tint; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhBloomSettings _settings;
};
