#include "scene/3d/components/PhBouncedLightComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhBouncedLightComponent3d::setIntensity(float intensity) {
  // With more than there is, two white walls would be brighter in each picture
  // than in the one before.
  intensity = std::clamp(intensity, 0.0f, 1.0f);
  if (_settings.intensity == intensity)
    return;
  _settings.intensity = intensity;
  notifyPropertyChanged("intensity");
}

void PhBouncedLightComponent3d::setDistance(float metres) {
  metres = std::clamp(metres, 0.01f, 10000.0f);
  if (_settings.distance == metres)
    return;
  _settings.distance = metres;
  notifyPropertyChanged("distance");
}

void PhBouncedLightComponent3d::setThickness(float metres) {
  metres = std::clamp(metres, 0.001f, 100.0f);
  if (_settings.thickness == metres)
    return;
  _settings.thickness = metres;
  notifyPropertyChanged("thickness");
}

void PhBouncedLightComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.bounces && _settings.intensity > 0.0f)
    effects.bounces = _settings;
}

PH_REGISTRATION {
  PhType<PhBouncedLightComponent3d>("BouncedLightComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Global Illumination")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Light goes on from what it falls on: a red wall tints the "
                "floor, and a screen or a glowing thing lights what is by it. "
                "In the picture of a camera; the editor's own view stays as it "
                "is. Only what is in the picture gives light: from what is "
                "outside or behind something, that of the environment comes. "
                "It falls on PBR materials only, and takes some pictures to "
                "follow a change. The first one in the scene is used.")
      .property("intensity", &PhBouncedLightComponent3d::intensity,
                &PhBouncedLightComponent3d::setIntensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "1 is as much as there is.")
      .property("distance", &PhBouncedLightComponent3d::distance,
                &PhBouncedLightComponent3d::setDistance)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 10000)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Nothing is lit by what is further away than this. The more, the "
            "coarser it is close by.")
      .property("thickness", &PhBouncedLightComponent3d::thickness,
                &PhBouncedLightComponent3d::setThickness)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far back things are taken to go, as only their front is "
            "seen. Light goes by behind them.");
}
