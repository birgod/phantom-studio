#include "scene/3d/components/PhLensEffectsComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhLensEffectsComponent3d::setVignette(float vignette) {
  vignette = std::clamp(vignette, 0.0f, 1.0f);
  if (_settings.vignette == vignette)
    return;
  _settings.vignette = vignette;
  notifyPropertyChanged("vignette");
}

void PhLensEffectsComponent3d::setVignetteSoftness(float softness) {
  softness = std::clamp(softness, 0.0f, 1.0f);
  if (_settings.vignetteSoftness == softness)
    return;
  _settings.vignetteSoftness = softness;
  notifyPropertyChanged("vignetteSoftness");
}

void PhLensEffectsComponent3d::setChromaticAberration(float aberration) {
  aberration = std::clamp(aberration, 0.0f, 1.0f);
  if (_settings.chromaticAberration == aberration)
    return;
  _settings.chromaticAberration = aberration;
  notifyPropertyChanged("chromaticAberration");
}

void PhLensEffectsComponent3d::setGrain(float grain) {
  grain = std::clamp(grain, 0.0f, 1.0f);
  if (_settings.grain == grain)
    return;
  _settings.grain = grain;
  notifyPropertyChanged("grain");
}

void PhLensEffectsComponent3d::setGrainSize(float size) {
  size = std::clamp(size, 0.5f, 16.0f);
  if (_settings.grainSize == size)
    return;
  _settings.grainSize = size;
  notifyPropertyChanged("grainSize");
}

void PhLensEffectsComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.lens)
    effects.lens = _settings;
}

void PhLensEffectsComponent3d::onStart() {
  PhPostEffect3d::onStart();
  _settings.time = 0.0;
}

void PhLensEffectsComponent3d::onUpdate(double deltaTime) {
  PhPostEffect3d::onUpdate(deltaTime);
  _settings.time += deltaTime;
}

PH_REGISTRATION {
  PhType<PhLensEffectsComponent3d>("LensEffectsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Lens Effects")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Dark corners, colour fringes and film grain, in every view of "
                "the scene. The first one in the scene is used.")
      .property("vignette", &PhLensEffectsComponent3d::vignette,
                &PhLensEffectsComponent3d::setVignette)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How dark the corners go; 1 is black.")
      .property("vignetteSoftness", &PhLensEffectsComponent3d::vignetteSoftness,
                &PhLensEffectsComponent3d::setVignetteSoftness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How far in from the corners the dark starts; 1 is from the "
            "middle.")
      .property("chromaticAberration",
                &PhLensEffectsComponent3d::chromaticAberration,
                &PhLensEffectsComponent3d::setChromaticAberration)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How far red and blue part towards the edges.")
      .property("grain", &PhLensEffectsComponent3d::grain,
                &PhLensEffectsComponent3d::setGrain)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How strong the grain is. It changes 24 times a second while the "
            "scene plays.")
      .property("grainSize", &PhLensEffectsComponent3d::grainSize,
                &PhLensEffectsComponent3d::setGrainSize)
      .meta(PhMeta::Min, 0.5)
      .meta(PhMeta::Max, 8)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "In pixels of a picture 1080 high; it looks the same at any "
            "resolution.");
}
