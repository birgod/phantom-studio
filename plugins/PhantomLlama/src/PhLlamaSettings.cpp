#include "PhLlamaSettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhLlamaSettings>("PhLlamaSettings")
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
            "Local GGUF model file. Falls back to the PHANTOM_LLAMA_MODEL "
            "environment variable when empty.");
}
