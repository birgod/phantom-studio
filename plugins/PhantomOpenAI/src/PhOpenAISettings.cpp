#include "PhOpenAISettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhOpenAISettings>("PhOpenAISettings")
      .module("OpenAI")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .property("apiKey", &PhOpenAISettings::apiKey)
      .meta(PhMeta::Secret, true)
      .meta(PhMeta::Description,
            "OpenAI API key. Falls back to the OPENAI_API_KEY environment "
            "variable when empty.")
      .property("model", &PhOpenAISettings::model)
      .meta(PhMeta::Description, "Model to use when a request names none.");
}
