#include "PhAxisSettings.hpp"

#include <core/PhObjectMeta.hpp>
#include <os/PhEnvironment.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>

std::string phAxisPassword(const std::string &user, const std::string &host) {
  if (const auto *settings = PhSettingsServer::section<PhAxisSettings>()) {
    for (const std::string &key : {user + "@" + host, host})
      if (const auto it = settings->passwords.find(key);
          it != settings->passwords.end())
        return it->second;
  }
  return PhEnvironment::get("PHANTOM_AXIS_PASSWORD").value_or("");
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
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "AXIS cameras' passwords, under \"user@host\" (or \"host\" for any "
            "user). A camera asset names the host and user; the password "
            "never leaves this file.");
}
