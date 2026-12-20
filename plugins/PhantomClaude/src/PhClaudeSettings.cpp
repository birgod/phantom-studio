#include "PhClaudeSettings.hpp"

#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhClaudeSettings>("ClaudeSettings")
      .module("Claude")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .property("apiKey", &PhClaudeSettings::apiKey)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Anthropic API key. Falls back to the ANTHROPIC_API_KEY "
            "environment variable when empty.")
      .property("model", &PhClaudeSettings::model)
      .meta(
          PhMeta::Description,
          "Model to use when a request names none. Empty uses claude-opus-5.");
}
