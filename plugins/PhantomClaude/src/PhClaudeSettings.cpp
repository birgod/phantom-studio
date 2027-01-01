#include "PhClaudeSettings.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiOptions.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

#include <utility>

std::string PhClaudeSettings::modelOptions() const {
  return phAiModelOptions("claude", model);
}

void PhClaudeSettings::applied() {
  // Another key or address may have other models.
  std::string from = apiKey;
  if (from == std::exchange(_modelsFrom, from))
    return;
  if (auto *server = PhEngine::instance().findSubsystem<PhAiServer>())
    server->forgetModelNames("claude");
}

PH_REGISTRATION {
  PhType<PhClaudeSettings>("ClaudeSettings")
      .module("Claude")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "AI")
      .property("apiKey", &PhClaudeSettings::apiKey)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Anthropic API key. Falls back to the ANTHROPIC_API_KEY "
            "environment variable when empty.")
      .property("model", &PhClaudeSettings::model)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "Model to use when a request names none. Empty uses "
            "claude-opus-5-6.")
      .method("modelOptions", &PhClaudeSettings::modelOptions)
      .meta(PhMeta::ReadOnly);
}
