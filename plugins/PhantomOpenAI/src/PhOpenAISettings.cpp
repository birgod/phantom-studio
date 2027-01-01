#include "PhOpenAISettings.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiOptions.hpp>
#include <ai/PhAiServer.hpp>
#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

#include <utility>

std::string PhOpenAISettings::modelOptions() const {
  return phAiModelOptions("openai", model);
}

std::string PhOpenAISettings::embeddingModelOptions() const {
  return "text-embedding-3-small\ntext-embedding-3-large";
}

std::string PhOpenAISettings::reasoningEffortOptions() const {
  return "\tDefault (the model's own)\nnone\tNone\nlow\tLow\nmedium\tMedium\n"
         "high\tHigh";
}

void PhOpenAISettings::applied() {
  // Another key or address may have other models.
  std::string from = baseUrl + "\n" + apiKey;
  if (from == std::exchange(_modelsFrom, from))
    return;
  if (auto *server = PhEngine::instance().findSubsystem<PhAiServer>())
    server->forgetModelNames("openai");
}

PH_REGISTRATION {
  PhEnum<PhOpenAIApiKind>("OpenAIApiKind")
      .module("OpenAI")
      .value("Auto", PhOpenAIApiKind::Auto)
      .value("Responses", PhOpenAIApiKind::Responses)
      .value("ChatCompletions", PhOpenAIApiKind::ChatCompletions);

  PhType<PhOpenAISettings>("OpenAISettings")
      .module("OpenAI")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "AI")
      .property("apiKey", &PhOpenAISettings::apiKey)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "OpenAI API key. Falls back to the OPENAI_API_KEY environment "
            "variable when empty.")
      .property("model", &PhOpenAISettings::model)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "Model to use when a request names none. Empty: gpt-5.5 at "
            "OpenAI, the first the server has elsewhere.")
      .property("embeddingModel", &PhOpenAISettings::embeddingModel)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "embeddingModelOptions")
      .meta(PhMeta::Description,
            "The model that embeds text, for Embed and Retrieve.")
      .property("baseUrl", &PhOpenAISettings::baseUrl)
      .meta(PhMeta::Description,
            "Where the API is: OpenAI's, or a server with the same API (a "
            "local one needs no key).")
      .property("api", &PhOpenAISettings::api)
      .meta(PhMeta::Description,
            "How a conversation is sent. Auto: the Responses API to OpenAI, "
            "Chat Completions to another server (LM Studio, vLLM, llama.cpp), "
            "which every one of them has.")
      .property("reasoningEffort", &PhOpenAISettings::reasoningEffort)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "reasoningEffortOptions")
      .meta(PhMeta::Description,
            "How long a reasoning model thinks: none, low, medium or high. "
            "Empty: the model's default.")
      .method("modelOptions", &PhOpenAISettings::modelOptions)
      .meta(PhMeta::ReadOnly)
      .method("embeddingModelOptions", &PhOpenAISettings::embeddingModelOptions)
      .meta(PhMeta::ReadOnly)
      .method("reasoningEffortOptions",
              &PhOpenAISettings::reasoningEffortOptions)
      .meta(PhMeta::ReadOnly);
}
