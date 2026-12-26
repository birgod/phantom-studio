#include "scene/3d/components/PhScreenReflectionsComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhScreenReflectionsComponent3d::setMaxRoughness(float roughness) {
  roughness = std::clamp(roughness, 0.0f, 1.0f);
  if (_settings.maxRoughness == roughness)
    return;
  _settings.maxRoughness = roughness;
  notifyPropertyChanged("maxRoughness");
}

void PhScreenReflectionsComponent3d::setDistance(float metres) {
  metres = std::clamp(metres, 0.01f, 10000.0f);
  if (_settings.distance == metres)
    return;
  _settings.distance = metres;
  notifyPropertyChanged("distance");
}

void PhScreenReflectionsComponent3d::setThickness(float metres) {
  metres = std::clamp(metres, 0.001f, 100.0f);
  if (_settings.thickness == metres)
    return;
  _settings.thickness = metres;
  notifyPropertyChanged("thickness");
}

void PhScreenReflectionsComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.reflections && _settings.maxRoughness > 0.0f)
    effects.reflections = _settings;
}

PH_REGISTRATION {
  PhType<PhScreenReflectionsComponent3d>("ScreenReflectionsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Screen Space Reflections")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Smooth floors, walls and metal mirror what else is in the "
                "picture of a camera; the editor's own view stays as it is. "
                "What is outside the picture or behind something in it is not "
                "mirrored: there the environment or a Reflection Probe is. PBR "
                "materials only. The first one in the scene is used.")
      .property("maxRoughness", &PhScreenReflectionsComponent3d::maxRoughness,
                &PhScreenReflectionsComponent3d::setMaxRoughness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "Surfaces up to this roughness mirror, fading out towards it. 0 "
            "is none.")
      .property("distance", &PhScreenReflectionsComponent3d::distance,
                &PhScreenReflectionsComponent3d::setDistance)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 10000)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "What is further from the surface than this is not mirrored.")
      .property("thickness", &PhScreenReflectionsComponent3d::thickness,
                &PhScreenReflectionsComponent3d::setThickness)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far back things are taken to go, as only their front is "
            "seen. Too little leaves gaps, too much draws things out.");
}
