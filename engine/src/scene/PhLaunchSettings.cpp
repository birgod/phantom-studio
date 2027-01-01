#include "scene/PhLaunchSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhLaunchSettings>("LaunchSettings")
      .module("Scene")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Project")
      .typeMeta(PhMeta::SettingsTitle, "Scenes at Launch")
      .typeMeta(PhMeta::Description,
                "What the project runs when it is started.")
      .property("scenes", &PhLaunchSettings::scenes)
      .meta(PhMeta::Description,
            "Scenes opened when the project starts (assets://Show.asset): by "
            "the runtime, and by the editor on top of the ones it was left "
            "with. Each plays if it was saved playing. Set them from Window > "
            "Scenes > Open These at Launch.");
}
