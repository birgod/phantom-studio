#include "settings/PhCredentialSettings.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhEngineConfig.hpp"

#include <format>

std::optional<std::string> phSecret(const std::string &name) {
  if (name.empty())
    return std::nullopt;
  const auto &given = PhEngine::instance().config().secrets;
  if (const auto found = given.find(name); found != given.end())
    return found->second;
  if (const auto found = given.find(PhEngineConfig::secretVariable(name));
      found != given.end())
    return found->second;
  const auto *settings = PhSettingsServer::section<PhCredentialSettings>();
  if (!settings)
    return std::nullopt;
  if (const auto found = settings->secrets.find(name);
      found != settings->secrets.end())
    return found->second;
  return std::nullopt;
}

PH_REGISTRATION {
  PhType<PhCredentialSettings>("CredentialSettings")
      .module("Settings")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Credentials")
      .type_meta(PhMeta::Description,
                 "Passwords and keys of this machine, by the name an asset "
                 "gives (a Database's credential, a Webhook's).")
      .property("secrets", &PhCredentialSettings::secrets)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Secrets by name. One given at launch (--secret name=..., or "
            "PH_SECRET_<NAME>) wins.");
}

void phSetSecret(const std::string &name, const std::string &value) {
  PhEngine::instance().post([name, value] {
    auto *settings = PhSettingsServer::section<PhCredentialSettings>();
    if (!settings)
      return;
    settings->secrets[name] = value;
    // A server of its own (a test's) is not the engine's: nothing to save.
    if (auto *server = PhEngine::instance().findSubsystem<PhSettingsServer>()) {
      server->notifyChanged(PhTypeRegistry::getType<PhCredentialSettings>(),
                            "secrets");
      server->saveScope(PhSettingsScope::User);
    }
  });
}

std::string phNoSecretMessage(const std::string &name) {
  return std::format("No secret '{}' on this machine: set it in the settings "
                     "(Credentials) or give --secret {}=...",
                     name, name);
}
