#include "PhAxisSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsServer.hpp>

#include <cstdlib>

std::string phAxisPassword(const std::string &user, const std::string &host) {
  if (const auto *settings = PhSettingsServer::section<PhAxisSettings>()) {
    for (const std::string &key : {user + "@" + host, host})
      if (const auto it = settings->passwords.find(key);
          it != settings->passwords.end())
        return it->second;
  }
  const char *env = std::getenv("PHANTOM_AXIS_PASSWORD");
  return env ? env : std::string();
}

PH_REGISTRATION {
  PhType<PhAxisSettings>("AxisSettings")
      .module("AXIS")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Hardware")
      .property("passwords", &PhAxisSettings::passwords)
      .meta(PhMeta::Secret, true)
      .meta(PhMeta::Description,
            "AXIS cameras' passwords, under \"user@host\" (or \"host\" for any "
            "user). A camera asset names the host and user; the password "
            "never leaves this file.");
}
