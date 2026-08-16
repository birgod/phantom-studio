#include "PhOutputBindings.hpp"
#include "PhEngine.hpp"
#include "PhOutputServer.hpp"
#include "PhReflection.hpp"

void PhOutputBindings::applied() {
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->syncOutputs();
}

PhOutputBinding PhOutputBindings::forOutput(const std::string &nodeId) const {
  for (const auto &b : bindings)
    if (b.output == nodeId)
      return b;
  PhOutputBinding fallback;
  fallback.output = nodeId;
  return fallback;
}

PH_REGISTRATION {
  PhType<PhOutputBinding>("OutputBinding")
      .module("Output")
      .constructor<>()
      .property("output", &PhOutputBinding::output)
      .property("display", &PhOutputBinding::display)
      .property("displayName", &PhOutputBinding::displayName)
      .property("fullscreen", &PhOutputBinding::fullscreen)
      .property("width", &PhOutputBinding::width)
      .property("height", &PhOutputBinding::height)
      .property("deviceId", &PhOutputBinding::deviceId);

  PhType<PhOutputBindings>("OutputBindings")
      .module("Output")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Output")
      .property("outputEnabled", &PhOutputBindings::outputEnabled)
      .meta(PhMeta::Description,
            "Whether this machine sends its outputs at all.")
      .property("bindings", &PhOutputBindings::bindings)
      .meta(PhMeta::Description,
            "Which display or device each screen uses on this machine.");
}
