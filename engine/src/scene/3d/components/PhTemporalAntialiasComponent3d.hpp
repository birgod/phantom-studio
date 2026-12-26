#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// Steadies edges and thin lines over several pictures (PhTemporalAntialias): in
// every picture a camera of the scene takes, but not in the editor's own view,
// nor in a panorama.
class PH_API PhTemporalAntialiasComponent3d : public PhPostEffect3d {
public:
  void setSteadiness(float share);
  float steadiness() const { return _settings.steadiness; }

  void addTo(PhPostEffects &effects) const override;

private:
  PhTemporalAntialiasSettings _settings;
};
