#include "settings/PhSettings.hpp"

#include "reflection/PhReflection.hpp"

PhSettingsScope phParseSettingsScope(std::string_view text) {
  return text == "Project" ? PhSettingsScope::Project : PhSettingsScope::User;
}

PhSettingsDomain phParseSettingsDomain(std::string_view text) {
  return text == "Runtime" ? PhSettingsDomain::Runtime
                           : PhSettingsDomain::Editor;
}

std::string_view phSettingsScopeName(PhSettingsScope scope) {
  return scope == PhSettingsScope::Project ? "Project" : "User";
}

std::string_view phSettingsDomainName(PhSettingsDomain domain) {
  return domain == PhSettingsDomain::Runtime ? "Runtime" : "Editor";
}

PH_REGISTRATION {
  PhEnum<PhSettingsScope>("SettingsScope")
      .module("Settings")
      .value("Project", PhSettingsScope::Project)
      .value("User", PhSettingsScope::User);

  PhEnum<PhSettingsDomain>("SettingsDomain")
      .module("Settings")
      .value("Runtime", PhSettingsDomain::Runtime)
      .value("Editor", PhSettingsDomain::Editor);

  // Carries no properties of its own: a section's file entry must contain the
  // section's own settings and nothing else.
  PhType<PhSettings>("Settings").module("Settings");
}
