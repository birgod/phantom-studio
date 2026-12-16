#include "PhOpenAISettings.hpp"

#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhEnum<PhOpenAIApiKind>("OpenAIApiKind")
      .module("OpenAI")
      .value("Auto", PhOpenAIApiKind::Auto)
      .value("Responses", PhOpenAIApiKind::Responses)
      .value("ChatCompletions", PhOpenAIApiKind::ChatCompletions);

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
      .meta(PhMeta::Description,
            "Model to use when a request names none. Empty: gpt-5.5 at "
            "OpenAI, the first the server has elsewhere.")
      .property("embeddingModel", &PhOpenAISettings::embeddingModel)
      .meta(PhMeta::Description,
            "The model that embeds text, for Embed and Retrieve.")
      .property("baseUrl", &PhOpenAISettings::baseUrl)
      .meta(PhMeta::Description,
            "Where the API is: OpenAI's, or a server with the same API (a "
            "local one needs no key).")
      .property(
          "api",
          [](const PhOpenAISettings &s) { return static_cast<int>(s.api); },
          [](PhOpenAISettings &s, int v) {
            s.api = static_cast<PhOpenAIApiKind>(v);
          })
      .meta(PhMeta::Enum, "OpenAIApiKind")
      .meta(PhMeta::Description,
            "How a conversation is sent. Auto: the Responses API to OpenAI, "
            "Chat Completions to another server (LM Studio, vLLM, llama.cpp), "
            "which every one of them has.")
      .property("reasoningEffort", &PhOpenAISettings::reasoningEffort)
      .meta(PhMeta::Description,
            "How long a reasoning model thinks: none, low, medium or high. "
            "Empty: the model's default.");
}
