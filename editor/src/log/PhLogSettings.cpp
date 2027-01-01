#include "log/PhLogSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhLogSettings>("LogSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "General")
      .property("historyLimit", &PhLogSettings::historyLimit)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Entries the Log panel keeps before dropping the oldest. 0 keeps "
            "everything, which grows without bound when something logs every "
            "frame.");
}
