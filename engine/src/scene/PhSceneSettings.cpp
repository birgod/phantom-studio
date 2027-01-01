#include "scene/PhSceneSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhSceneSettings>("SceneSettings")
      .module("Scene")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Project")
      .typeMeta(PhMeta::SettingsTitle, "New Scenes")
      .property("defaultFrameRate", &PhSceneSettings::defaultFrameRate)
      .meta(PhMeta::Description, "Frame rate given to newly created scenes.")
      .property("defaultColorMode", &PhSceneSettings::defaultColorMode)
      .meta(PhMeta::Description,
            "Colour mode given to newly created scenes: SDR, or HDR (linear "
            "light).");
}
