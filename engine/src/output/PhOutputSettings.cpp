#include "PhOutputSettings.hpp"
#include "PhEngine.hpp"
#include "PhOutputServer.hpp"
#include "PhReflection.hpp"

namespace {
void resync() {
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->syncFromSettings();
}
} // namespace

void PhOutputSettings::applied() { resync(); }

void PhOutputBindings::applied() { resync(); }

PhOutputBinding PhOutputBindings::forOutput(const std::string &name) const {
  for (const auto &b : bindings)
    if (b.output == name)
      return b;
  PhOutputBinding fallback;
  fallback.output = name;
  return fallback;
}

PH_REGISTRATION {
  PhEnum<PhOutputSourceKind>("OutputSourceKind")
      .module("Output")
      .value("Canvas", PhOutputSourceKind::Canvas);

  PhType<PhOutputSource>("OutputSource")
      .module("Output")
      .constructor<>()
      .property("kind", &PhOutputSource::kind)
      .property("scene", &PhOutputSource::scene)
      .property("objectId", &PhOutputSource::objectId);

  PhType<PhOutputConfig>("OutputConfig")
      .module("Output")
      .constructor<>()
      .property("name", &PhOutputConfig::name)
      .property("targetType", &PhOutputConfig::targetType)
      .property("targetName", &PhOutputConfig::targetName)
      .property("source", &PhOutputConfig::source)
      .property("layout", &PhOutputConfig::layout)
      .property("audioBus", &PhOutputConfig::audioBus)
      .property("enabled", &PhOutputConfig::enabled);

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

  PhType<PhOutputSettings>("OutputSettings")
      .module("Output")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Output")
      .property("outputs", &PhOutputSettings::outputs)
      .meta(PhMeta::Description,
            "Outputs this project defines: source, target type and layout.");

  PhType<PhOutputBindings>("OutputBindings")
      .module("Output")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Output")
      .property("bindings", &PhOutputBindings::bindings)
      .meta(PhMeta::Description,
            "Which display or device each output uses on this machine.");
}
