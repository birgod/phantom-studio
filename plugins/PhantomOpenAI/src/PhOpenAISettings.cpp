#include "PhOpenAISettings.hpp"

#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhOpenAISettings>("OpenAISettings")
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
      .meta(PhMeta::Description, "Model to use when a request names none.")
      .property("baseUrl", &PhOpenAISettings::baseUrl)
      .meta(PhMeta::Description,
            "Where the API is: OpenAI's, or a server with the same API (a "
            "local one needs no key).");
}
