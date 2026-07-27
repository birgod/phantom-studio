#include "PhSceneSettings.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhSceneSettings>("PhSceneSettings")
      .module("Scene")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Scene")
      .property("defaultFrameRate", &PhSceneSettings::defaultFrameRate)
      .meta(PhMeta::Description, "Frame rate given to newly created scenes.");
}
