#include "plugin/PhPluginSettings.hpp"

#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhReflectionArchive.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <filesystem>

namespace {

// The settings file of a project, from its folder or its phantom.toml.
std::filesystem::path settingsFile(const std::string &project) {
  std::filesystem::path root = PhFile::resolvePath(project);
  std::error_code error;
  if (!std::filesystem::is_directory(root, error))
    root = root.parent_path();
  return root / PhFilePath::fromUtf8(
                    PhSettingsServer::fileName(PhSettingsDomain::Runtime));
}

} // namespace

bool PhPluginSettings::isEnabled(const std::string &id) const {
  if (isLegacy())
    return std::ranges::find(disabled, id) == disabled.end();
  return std::ranges::find(enabled, id) != enabled.end();
}

std::string PhPluginSettings::versionOf(const std::string &id) const {
  const auto it = versions.find(id);
  return it == versions.end() ? std::string() : it->second;
}

PhPluginSettings PhPluginSettings::of(const std::string &project) {
  PhPluginSettings settings;
  PhFile file(PhFilePath::toUtf8(settingsFile(project)));
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return settings;
  PhTypeInfo *type = PhTypeRegistry::getType<PhPluginSettings>();
  const PhArchive sections =
      PhArchive::parse(file.readAll(), PhArchive::Format::TOML);
  if (const PhArchive *section = sections.find(type->name()))
    PhReflectionArchive::load(&settings, type, *section);
  return settings;
}

bool PhPluginSettings::write(const std::string &project,
                             const PhPluginSettings &settings) {
  const std::string path = PhFilePath::toUtf8(settingsFile(project));
  PhArchive sections = PhArchive::object();
  if (auto read = PhArchiveFile::read(path, PhArchive::Format::TOML);
      read && read->isObject())
    sections = std::move(*read);
  PhTypeInfo *type = PhTypeRegistry::getType<PhPluginSettings>();
  PhPluginSettings copy = settings;
  PhArchive section = PhArchive::object();
  // As PhSettingsServer writes a section: the table is named after the type.
  const PhArchive saved = PhReflectionArchive::save(&copy, type);
  for (const auto &[name, value] : saved.members())
    if (name != "__type")
      section[name] = value;
  sections[type->name()] = std::move(section);
  return PhArchiveFile::write(path, std::move(sections),
                              PhArchive::Format::TOML);
}

bool PhLocalPluginSettings::isDisabled(const std::string &id) const {
  return std::ranges::find(disabled, id) != disabled.end();
}

bool PhLocalPluginSettings::isQuarantined(const std::string &id) const {
  return std::ranges::find(quarantined, id) != quarantined.end();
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
      .typeMeta(PhMeta::SettingsTitle, "Plugins")
      .typeMeta(PhMeta::SettingsPage, "PluginsPage.qml")
      .property("enabled", &PhPluginSettings::enabled)
      .meta(PhMeta::Description,
            "The plugins this project uses, by id; their dependencies come "
            "with them")
      .property("versions", &PhPluginSettings::versions)
      .meta(PhMeta::Description, "The versions of them it needs, by id: a "
                                 "range such as '>=0.3, <0.5'. "
                                 "One not named here is any version")
      .property("disabled", &PhPluginSettings::disabled)
      .meta(PhMeta::Description,
            "Before 'enabled' existed: the plugins turned off. Read until the "
            "project is opened once")
      .meta(PhMeta::EditorVisible, false)
      .property("format", &PhPluginSettings::format)
      .meta(PhMeta::EditorVisible, false);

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
      .property("quarantined", &PhLocalPluginSettings::quarantined);
}
