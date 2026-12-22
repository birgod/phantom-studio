#pragma once

#include "render/PhPostEffects.hpp"
#include "scene/3d/PhPostEffect3d.hpp"

// What a lens and film leave on a picture: dark corners, colours parting
// towards the edges, grain. A panorama has no corners and no lens, and gets
// only the grain.
class PH_API PhLensEffectsComponent3d : public PhPostEffect3d {
public:
  void setVignette(float vignette);
  float vignette() const { return _settings.vignette; }
  void setVignetteSoftness(float softness);
  float vignetteSoftness() const { return _settings.vignetteSoftness; }
  void setChromaticAberration(float aberration);
  float chromaticAberration() const { return _settings.chromaticAberration; }
  void setGrain(float grain);
  float grain() const { return _settings.grain; }
  void setGrainSize(float size);
  float grainSize() const { return _settings.grainSize; }

  void addTo(PhPostEffects &effects) const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;

private:
  // Its time is the scene's, stepped: grain goes by it, so the same moment of
  // a show has the same grain however long it took to draw.
  PhLensEffectsSettings _settings;
};
