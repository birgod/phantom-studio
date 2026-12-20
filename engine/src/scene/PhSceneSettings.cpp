#include "scene/PhSceneSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhSceneSettings>("SceneSettings")
      .module("Scene")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Scene")
      .property("defaultFrameRate", &PhSceneSettings::defaultFrameRate)
      .meta(PhMeta::Description, "Frame rate given to newly created scenes.")
      .property("defaultColorMode", &PhSceneSettings::defaultColorMode)
      .meta(PhMeta::Description,
            "Colour mode given to newly created scenes: SDR, or HDR (linear "
            "light).");
}
