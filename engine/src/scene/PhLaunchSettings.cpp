#include "scene/PhLaunchSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhLaunchSettings>("LaunchSettings")
      .module("Scene")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Startup")
      .type_meta(PhMeta::Description,
                 "What the project runs when it is started.")
      .property("scenes", &PhLaunchSettings::scenes)
      .meta(PhMeta::Description,
            "Scenes opened when the project starts (assets://Show.asset): by "
            "the runtime, and by the editor on top of the ones it was left "
            "with. Each plays if it was saved playing. Set them from Window > "
            "Scenes > Open These at Launch.");
}
