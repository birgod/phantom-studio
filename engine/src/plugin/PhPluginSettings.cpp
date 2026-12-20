#include "plugin/PhPluginSettings.hpp"

#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhReflectionArchive.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <filesystem>

bool PhPluginSettings::isDisabled(const std::string &id) const {
  return std::ranges::find(disabled, id) != disabled.end();
}

PhPluginSettings PhPluginSettings::of(const std::string &project) {
  PhPluginSettings settings;
  std::filesystem::path root = PhFile::resolvePath(project);
  std::error_code error;
  if (!std::filesystem::is_directory(root, error))
    root = root.parent_path();
  const auto path = root / PhFilePath::fromUtf8(PhSettingsServer::fileName(
                               PhSettingsDomain::Runtime));
  PhFile file(PhFilePath::toUtf8(path));
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return settings;
  PhTypeInfo *type = PhTypeRegistry::getType<PhPluginSettings>();
  const PhArchive sections =
      PhArchive::parse(file.readAll(), PhArchive::Format::TOML);
  if (const PhArchive *section = sections.find(type->name()))
    PhReflectionArchive::load(&settings, type, *section);
  return settings;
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
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Plugins")
      // A list of plugins is not a property grid: the page shows versions,
      // states, reasons and licenses. See PhMeta::SettingsPage.
      .typeMeta(PhMeta::SettingsPage, "PluginsPage.qml")
      .property("disabled", &PhPluginSettings::disabled);

  PhType<PhLocalPluginSettings>("LocalPluginSettings")
      .module("Plugin")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Plugins")
      // Edited from the Plugins page, not from a row of its own.
      .typeMeta(PhMeta::EditorVisible, false)
      .property("disabled", &PhLocalPluginSettings::disabled)
      .property("enabled", &PhLocalPluginSettings::enabled)
      .property("quarantined", &PhLocalPluginSettings::quarantined);
}
