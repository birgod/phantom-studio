#include "output/PhOutputBindings.hpp"

#include "PhEngine.hpp"
#include "output/PhOutputServer.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

#include <algorithm>

void PhOutputBindings::applied() {
  if (auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>())
    outputs->syncOutputs();
}

PhOutputBinding
PhOutputBindings::forTarget(const std::string &resourceId) const {
  for (const auto &b : bindings)
    if (b.target == resourceId)
      return b;
  PhOutputBinding fallback;
  fallback.target = resourceId;
  return fallback;
}

PhOutputBinding &PhOutputBindings::recordFor(const std::string &resourceId) {
  for (auto &b : bindings)
    if (b.target == resourceId)
      return b;
  PhOutputBinding fresh;
  fresh.target = resourceId;
  bindings.push_back(std::move(fresh));
  return bindings.back();
}

void PhOutputBindings::forget(const std::string &resourceId) {
  std::erase_if(bindings, [&](const PhOutputBinding &b) {
    return b.target == resourceId;
  });
}

PH_REGISTRATION {
  PhType<PhOutputBinding>("OutputBinding")
      .module("Output")
      .constructor<>()
      .property("target", &PhOutputBinding::target)
      .property("deviceId", &PhOutputBinding::deviceId);

  PhType<PhOutputBindings>("OutputBindings")
      .module("Output")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Output & Show")
      .typeMeta(PhMeta::SettingsTitle, "Outputs")
      // Its own page: what a person needs here is one row per output device
      // the project defines -- including the ones nobody has cast yet, which a
      // grid over this list cannot show because there is no row for them.
      .typeMeta(PhMeta::SettingsPage, "OutputBindingsPage.qml")
      .property("outputEnabled", &PhOutputBindings::outputEnabled)
      .meta(PhMeta::Description,
            "Whether this machine sends its outputs at all.")
      .property("bindings", &PhOutputBindings::bindings)
      .meta(PhMeta::Description,
            "Which piece of hardware fills each output device's role on this\n"
            "machine. How a device presents is on the device asset itself.");
}
