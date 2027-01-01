#include "resource/PhResourceSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhResourceSettings>("ResourceSettings")
      .module("Resource")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Rendering")
      .typeMeta(PhMeta::SettingsTitle, "Memory")
      .property("memoryBudgetMb", &PhResourceSettings::memoryBudgetMb)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Megabytes of loaded content kept while nothing uses it; past "
            "this, the longest unused is let go and read again when needed. "
            "0 = a quarter of this machine's memory.");
}
