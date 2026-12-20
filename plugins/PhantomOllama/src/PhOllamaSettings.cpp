#include "PhOllamaSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhOllamaSettings>("OllamaSettings")
      .module("Ollama")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Ollama: where it runs, and how it is asked when a node does "
                 "not say.")
      .property("url", &PhOllamaSettings::url)
      .meta(PhMeta::Description,
            "Where Ollama answers. Its own default is this machine's port "
            "11434.")
      .property("model", &PhOllamaSettings::model)
      .meta(PhMeta::Description,
            "The model when a node names none; empty: the first it has.")
      .property("embeddingModel", &PhOllamaSettings::embeddingModel)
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
            "0: Ollama's own, 5). Loading it again takes seconds.");
}
