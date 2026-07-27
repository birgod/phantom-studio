#include "PhMcpSettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhMcpSettings>("PhMcpSettings")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::Category, "AI")
      .property("enabled", &PhMcpSettings::enabled)
      .meta(PhMeta::Description,
            "Host an MCP endpoint external AI tools can drive this editor "
            "through.")
      .property("port", &PhMcpSettings::port)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .property("token", &PhMcpSettings::token)
      .meta(PhMeta::Secret, true)
      .meta(PhMeta::Description, "Required of clients when set.")
      .property("tools", &PhMcpSettings::tools)
      .meta(PhMeta::Description, "Tools to expose. Empty exposes all of them.");
}
