#include "PhLlamaSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhLlamaSettings>("LlamaSettings")
      .module("Llama")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .property("modelPath", &PhLlamaSettings::modelPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "GGUF models (*.gguf)")
      .meta(PhMeta::Description,
            "The GGUF model a node uses when its model is Default. Empty: the "
            "PHANTOM_LLAMA_MODEL environment variable, then the project's "
            "first GGUF asset. A model imported into the project travels with "
            "it; this one stays on this computer.");
}
