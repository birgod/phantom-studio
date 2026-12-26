#include "scene/3d/components/PhTemporalAntialiasComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

void PhTemporalAntialiasComponent3d::setSteadiness(float share) {
  share = std::clamp(share, 0.0f, 0.98f);
  if (_settings.steadiness == share)
    return;
  _settings.steadiness = share;
  notifyPropertyChanged("steadiness");
}

void PhTemporalAntialiasComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.temporal && _settings.steadiness > 0.0f)
    effects.temporal = _settings;
}

PH_REGISTRATION {
  PhType<PhTemporalAntialiasComponent3d>("TemporalAntialiasComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Temporal Antialiasing")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Smooths edges and thin lines, and keeps them from flickering, "
                "by laying each picture of a camera over the ones before it; "
                "the editor's own view stays as it is. What bends, streams or "
                "is seen through may leave a faint trail. The first one in the "
                "scene is used.")
      .property("steadiness", &PhTemporalAntialiasComponent3d::steadiness,
                &PhTemporalAntialiasComponent3d::setSteadiness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 0.98)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much of the pictures before stays in each: more is smoother, "
            "and slower to follow a change of light. 0 is none.");
}
