#include "scene/3d/components/PhSpecularAntialiasComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhSpecularAntialiasComponent3d::setStrength(float share) {
  share = std::clamp(share, 0.0f, 1.0f);
  if (_settings.strength == share)
    return;
  _settings.strength = share;
  notifyPropertyChanged("strength");
}

void PhSpecularAntialiasComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.highlights && _settings.strength > 0.0f)
    effects.highlights = _settings;
}

PH_REGISTRATION {
  PhType<PhSpecularAntialiasComponent3d>("SpecularAntialiasComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Specular Antialiasing")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Keeps small highlights from flickering as things move, by "
                "spreading them where a surface bends a lot within a pixel. "
                "Costs next to nothing, and works together with the other "
                "antialiasing. The first one in the scene is used.")
      .property("strength", &PhSpecularAntialiasComponent3d::strength,
                &PhSpecularAntialiasComponent3d::setStrength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much rougher it is taken to be there. 0 changes nothing.");
}
