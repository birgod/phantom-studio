#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Less light from all round in corners, creases and under what stands on a
// floor: in every view of the scene, the editor's own too, but not in a
// panorama. What glows is as bright as it was.
class PH_API PhAmbientOcclusionComponent3d : public PhPostEffect3d {
public:
  void setRadius(float metres);
  float radius() const { return _settings.radius; }
  void setIntensity(float intensity);
  float intensity() const { return _settings.intensity; }
  void setDirectLight(float share);
  float directLight() const { return _settings.directLight; }
  void setByMaterial(bool v);
  bool byMaterial() const { return _settings.byMaterial; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhAmbientOcclusionSettings _settings;
};
