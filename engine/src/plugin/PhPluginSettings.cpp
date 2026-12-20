#include "plugin/PhPluginSettings.hpp"

#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

#include <algorithm>

bool PhPluginSettings::isDisabled(const std::string &id) const {
  return std::ranges::find(disabled, id) != disabled.end();
}

bool PhLocalPluginSettings::isQuarantined(const std::string &id) const {
  return std::ranges::find(quarantined, id) != quarantined.end();
}

int PhLocalPluginSettings::overrideFor(const std::string &id) const {
  if (std::ranges::find(disabled, id) != disabled.end())
    return -1;
  if (std::ranges::find(enabled, id) != enabled.end())
    return 1;
  return 0;
}

PH_REGISTRATION {
  PhType<PhPluginSettings>("PluginSettings")
      .module("Plugin")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Plugins")
      // A list of plugins is not a property grid: the page shows versions,
      // states, reasons and licenses. See PhMeta::SettingsPage.
      .type_meta(PhMeta::SettingsPage, "PluginsPage.qml")
      .property("disabled", &PhPluginSettings::disabled);

  PhType<PhLocalPluginSettings>("LocalPluginSettings")
      .module("Plugin")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Plugins")
      // Edited from the Plugins page, not from a row of its own.
      .type_meta(PhMeta::EditorVisible, false)
      .property("disabled", &PhLocalPluginSettings::disabled)
      .property("enabled", &PhLocalPluginSettings::enabled)
      .property("quarantined", &PhLocalPluginSettings::quarantined);
}
