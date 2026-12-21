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
      .property("enabled", &PhPluginInfo::enabled)
      .meta(PhMeta::Description,
            "The project uses it: it lists it (PluginSettings.enabled), or a "
            "plugin it lists needs it (neededBy)")
      .property("neededBy", &PhPluginInfo::neededBy)
      .meta(PhMeta::Description,
            "The plugins the project lists that bring this one with them; "
            "empty when the project lists it itself")
      .property("resident", &PhPluginInfo::resident)
      .meta(PhMeta::Description,
            "Once loaded it stays until the process ends")
      .property("reopenRequired", &PhPluginInfo::reopenRequired)
      .meta(PhMeta::Description,
            "Turned off and still running: it is unloaded as a project is "
            "opened next, this one included")
      .property("restartRequired", &PhPluginInfo::restartRequired)
      .meta(PhMeta::Description,
            "The next start changes something about it: it was turned off and "
            "cannot leave the process (resident), or a new copy waits to take "
            "its place")
      .method("isActive", &PhPluginInfo::isActive);
}
