#include "PhGeminiSettings.hpp"

#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhGeminiSettings>("GeminiSettings")
      .module("Gemini")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .property("apiKey", &PhGeminiSettings::apiKey)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Google AI API key. Falls back to GEMINI_API_KEY, then "
            "GOOGLE_API_KEY, when empty.")
      .property("model", &PhGeminiSettings::model)
      .meta(PhMeta::Description, "Model to use when a request names none.");
}
