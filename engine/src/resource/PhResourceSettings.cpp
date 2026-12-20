#include "resource/PhResourceSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhResourceSettings>("ResourceSettings")
      .module("Resource")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Resources")
      .property("memoryBudgetMb", &PhResourceSettings::memoryBudgetMb)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Megabytes of loaded content kept while nothing uses it; past "
            "this, the longest unused is let go and read again when needed. "
            "0 = a quarter of this machine's memory.");
}
