#include "scene/3d/components/PhAmbientOcclusionComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhAmbientOcclusionComponent3d::setRadius(float metres) {
  metres = std::clamp(metres, 0.01f, 100.0f);
  if (_settings.radius == metres)
    return;
  _settings.radius = metres;
  notifyPropertyChanged("radius");
}

void PhAmbientOcclusionComponent3d::setIntensity(float intensity) {
  intensity = std::clamp(intensity, 0.0f, 4.0f);
  if (_settings.intensity == intensity)
    return;
  _settings.intensity = intensity;
  notifyPropertyChanged("intensity");
}

void PhAmbientOcclusionComponent3d::setDirectLight(float share) {
  share = std::clamp(share, 0.0f, 1.0f);
  if (_settings.directLight == share)
    return;
  _settings.directLight = share;
  notifyPropertyChanged("directLight");
}

void PhAmbientOcclusionComponent3d::setByMaterial(bool v) {
  if (_settings.byMaterial == v)
    return;
  _settings.byMaterial = v;
  notifyPropertyChanged("byMaterial");
}

void PhAmbientOcclusionComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.ambientOcclusion && _settings.intensity > 0.0f)
    effects.ambientOcclusion = _settings;
}

PH_REGISTRATION {
  PhType<PhAmbientOcclusionComponent3d>("AmbientOcclusionComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Ambient Occlusion")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Darkens corners, creases and where things touch: the light "
                "from all round (the ambient light, the environment) that does "
                "not get there. What is outside the picture keeps no light "
                "out. The first one in the scene is used.")
      .property("radius", &PhAmbientOcclusionComponent3d::radius,
                &PhAmbientOcclusionComponent3d::setRadius)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far off something still keeps light from a point.")
      .property("intensity", &PhAmbientOcclusionComponent3d::intensity,
                &PhAmbientOcclusionComponent3d::setIntensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "1 is as dark as it would be, 2 twice over, 0 nothing.")
      .property("directLight", &PhAmbientOcclusionComponent3d::directLight,
                &PhAmbientOcclusionComponent3d::setDirectLight)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much of it darkens the light of the scene's lamps too: 0 "
            "leaves that to their shadows.")
      .property("byMaterial", &PhAmbientOcclusionComponent3d::byMaterial,
                &PhAmbientOcclusionComponent3d::setByMaterial)
      .meta(PhMeta::Description,
            "Goes by what a surface is like: in light corners light is thrown "
            "on, and they are less dark and deeper in colour; smooth things "
            "mirror past what closes a corner. Holds for the occlusion maps of "
            "the materials, too. Off, all are as dark.");
}
