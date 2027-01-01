#include "PhOllamaSettings.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiOptions.hpp>
#include <ai/PhAiServer.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

#include <utility>

std::string PhOllamaSettings::modelOptions() const {
  return phAiModelOptions("ollama", model);
}

std::string PhOllamaSettings::embeddingModelOptions() const {
  // Without the first line, which says what an empty chat model means.
  const std::string options = phAiModelOptions("ollama", embeddingModel);
  const size_t end = options.find('\n');
  return end == std::string::npos ? std::string() : options.substr(end + 1);
}

void PhOllamaSettings::applied() {
  // Another key or address may have other models.
  std::string from = url;
  if (from == std::exchange(_modelsFrom, from))
    return;
  if (auto *server = PhEngine::instance().findSubsystem<PhAiServer>())
    server->forgetModelNames("ollama");
}

PH_REGISTRATION {
  PhType<PhOllamaSettings>("OllamaSettings")
      .module("Ollama")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "AI")
      .typeMeta(PhMeta::Description,
                "Ollama: where it runs, and how it is asked when a node does "
                "not say.")
      .property("url", &PhOllamaSettings::url)
      .meta(PhMeta::Description,
            "Where Ollama answers. Its own default is this machine's port "
            "11434.")
      .property("model", &PhOllamaSettings::model)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "The model when a node names none; empty: the first it has.")
      .property("embeddingModel", &PhOllamaSettings::embeddingModel)
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::OptionsMethod, "embeddingModelOptions")
      .meta(PhMeta::Description,
            "The model that embeds text, for Embed and Retrieve.")
      .property("thinking", &PhOllamaSettings::thinking)
      .meta(PhMeta::Description,
            "Whether a thinking model (Qwen3, DeepSeek-R1) thinks before it "
            "answers: better answers, much slower.")
      .property("contextLength", &PhOllamaSettings::contextLength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Tokens the model holds at once; 0 is Ollama's own, a few "
            "thousand on a small machine, past which the start of a "
            "conversation is cut without a word. More takes more memory.")
      .property("keepAliveMinutes", &PhOllamaSettings::keepAliveMinutes)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Description,
            "Minutes the model stays loaded after a request (-1: for ever, "
            "0: Ollama's own, 5). Loading it again takes seconds.")
      .method("modelOptions", &PhOllamaSettings::modelOptions)
      .meta(PhMeta::ReadOnly)
      .method("embeddingModelOptions", &PhOllamaSettings::embeddingModelOptions)
      .meta(PhMeta::ReadOnly);
}
