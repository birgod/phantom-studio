#include "plugin/PhPluginTypes.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhPluginState>("PluginState")
      .module("Plugin")
      .value("Discovered", PhPluginState::Discovered)
      .value("Disabled", PhPluginState::Disabled)
      .value("Unsupported", PhPluginState::Unsupported)
      .value("Incompatible", PhPluginState::Incompatible)
      .value("Unresolved", PhPluginState::Unresolved)
      .value("Failed", PhPluginState::Failed)
      .value("Loaded", PhPluginState::Loaded)
      .value("Active", PhPluginState::Active);

  PhType<PhPluginInfo>("PluginInfo")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhPluginInfo::id)
      .property("name", &PhPluginInfo::name)
      .property("version", &PhPluginInfo::version)
      .property("author", &PhPluginInfo::author)
      .property("description", &PhPluginInfo::description)
      .property("category", &PhPluginInfo::category)
      .property("bundleDir", &PhPluginInfo::bundleDir)
      .property("icon", &PhPluginInfo::icon)
      .property("state", &PhPluginInfo::state)
      .property("statusMessage", &PhPluginInfo::statusMessage)
      .property("depends", &PhPluginInfo::depends)
      .property("licenses", &PhPluginInfo::licenses)
      .property("providedTypes", &PhPluginInfo::providedTypes)
      .property("defaultEnabled", &PhPluginInfo::defaultEnabled)
      .property("enabled", &PhPluginInfo::enabled)
      .property("restartRequired", &PhPluginInfo::restartRequired)
      .meta(PhMeta::Description,
            "The next start changes something about it: it was turned off and "
            "still runs, or a new copy waits to take its place")
      .method("isActive", &PhPluginInfo::isActive);
}
