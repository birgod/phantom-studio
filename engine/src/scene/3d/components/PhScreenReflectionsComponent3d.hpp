#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Smooth surfaces mirror what the picture shows (PhScreenReflections): in every
// picture a camera of the scene takes, but not in the editor's own view, nor in
// a panorama.
class PH_API PhScreenReflectionsComponent3d : public PhPostEffect3d {
public:
  void setMaxRoughness(float roughness);
  float maxRoughness() const { return _settings.maxRoughness; }
  void setDistance(float metres);
  float distance() const { return _settings.distance; }
  void setThickness(float metres);
  float thickness() const { return _settings.thickness; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhScreenReflectionsSettings _settings;
};
