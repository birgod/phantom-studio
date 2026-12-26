#include "PhOnlineAssetsSettings.hpp"

#include <core/PhObjectMeta.hpp>
#include <core/PhString.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsMeta.hpp>
#include <settings/PhSettingsServer.hpp>

std::string phSketchfabToken() {
  if (const auto *settings =
          PhSettingsServer::section<PhOnlineAssetsSettings>())
    if (const auto token = PhString::trim(settings->sketchfabToken);
        !token.empty())
      return std::string(token);
  const std::string secret = phSecret("Sketchfab").value_or("");
  return std::string(PhString::trim(secret));
}

PH_REGISTRATION {
  PhType<PhOnlineAssetsSettings>("OnlineAssetsSettings")
      .module("OnlineAssets")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Plugins")
      .typeMeta(PhMeta::Description,
                "Accounts for the sites of the Online Assets panel. Poly "
                "Haven, ambientCG and BlendKit need none. Sketchfab gives "
                "models to who has an account there, which is free: sign in, "
                "and copy the API token from "
                "https://sketchfab.com/settings/password.")
      .property("sketchfabToken", &PhOnlineAssetsSettings::sketchfabToken)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "From https://sketchfab.com/settings/password. It stays on this "
            "machine and is sent to Sketchfab alone.");
}
