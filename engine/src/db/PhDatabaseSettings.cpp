#include "db/PhDatabaseSettings.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhEngineConfig.hpp"

std::optional<std::string> phDatabasePassword(const std::string &credential) {
  if (credential.empty())
    return std::nullopt;
  const auto &given = PhEngine::getInstance().getConfig().databasePasswords;
  if (const auto found = given.find(credential); found != given.end())
    return found->second;
  if (const auto found =
          given.find(PhEngineConfig::credentialVariable(credential));
      found != given.end())
    return found->second;
  const auto *settings = PhSettingsServer::section<PhDatabaseSettings>();
  if (!settings)
    return std::nullopt;
  if (const auto found = settings->passwords.find(credential);
      found != settings->passwords.end())
    return found->second;
  return std::nullopt;
}

PH_REGISTRATION {
  PhType<PhDatabaseSettings>("DatabaseSettings")
      .module("Database")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Database")
      .property("passwords", &PhDatabaseSettings::passwords)
      .meta(PhMeta::Secret, true)
      .meta(PhMeta::Description,
            "Database passwords by the credential name a Database asset "
            "gives. A password given at launch (--db-password) wins.");
}
