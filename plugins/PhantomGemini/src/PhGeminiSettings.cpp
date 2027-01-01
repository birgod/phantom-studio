#include "PhGeminiSettings.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiOptions.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

#include <utility>

std::string PhGeminiSettings::modelOptions() const {
  return phAiModelOptions("gemini", model);
}

void PhGeminiSettings::applied() {
  // Another key or address may have other models.
  std::string from = apiKey;
  if (from == std::exchange(_modelsFrom, from))
    return;
  if (auto *server = PhEngine::instance().findSubsystem<PhAiServer>())
    server->forgetModelNames("gemini");
}

PH_REGISTRATION {
  PhType<PhGeminiSettings>("GeminiSettings")
      .module("Gemini")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "AI")
      .property("apiKey", &PhGeminiSettings::apiKey)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Google AI API key. Falls back to GEMINI_API_KEY, then "
            "GOOGLE_API_KEY, when empty.")
      .property("model", &PhGeminiSettings::model)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description, "Model to use when a request names none.")
      .method("modelOptions", &PhGeminiSettings::modelOptions)
      .meta(PhMeta::ReadOnly);
}
