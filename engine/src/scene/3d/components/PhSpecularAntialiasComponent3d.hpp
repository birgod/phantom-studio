#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Highlights that stay as things move: where a surface bends a lot from one
// pixel to the next, a fold, a rivet far off, a fine normal map, it is as much
// rougher there. In every view of the scene, the editor's own too, of the PBR
// materials and the shader graphs lit as they are.
class PH_API PhSpecularAntialiasComponent3d : public PhPostEffect3d {
public:
  void setStrength(float share);
  float strength() const { return _settings.strength; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhSpecularAntialiasSettings _settings;
};
