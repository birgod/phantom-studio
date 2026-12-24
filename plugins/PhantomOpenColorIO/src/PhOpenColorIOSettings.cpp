#include "PhOpenColorIOSettings.hpp"

#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>
#include "PhOpenColorIOProvider.hpp"

std::string PhOpenColorIOSettings::builtinConfigOptions() const {
  std::string options =
      "\tDefault (" + std::string(PhOpenColorIOProvider::kDefaultConfig) + ")";
  for (const auto &name : PhOpenColorIOProvider::builtinConfigs())
    options += "\n" + name;
  return options;
}

void PhOpenColorIOSettings::applied() {
  PhOpenColorIOProvider::shared()->setConfiguration(builtinConfig, configFile);
}

PH_REGISTRATION {
  PhType<PhOpenColorIOSettings>("OpenColorIOSettings")
      .module("OpenColorIO")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Rendering")
      .typeMeta(PhMeta::Description,
                "The OpenColorIO configuration the project's View Transforms "
                "choose their displays and views from.")
      .method("builtinConfigOptions",
              &PhOpenColorIOSettings::builtinConfigOptions)
      .property("builtinConfig", &PhOpenColorIOSettings::builtinConfig)
      .meta(PhMeta::Label, "Built-in Configuration")
      .meta(PhMeta::OptionsMethod, "builtinConfigOptions")
      .meta(PhMeta::Description,
            "One of the ACES configurations OpenColorIO comes with. The same "
            "name is the same picture in every version of the plugin.")
      .property("configFile", &PhOpenColorIOSettings::configFile)
      .meta(PhMeta::Label, "Configuration File")
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "OpenColorIO configurations (*.ocio *.ocioz)")
      .meta(PhMeta::Description,
            "A configuration of your own, used in place of the built-in one.");
}
