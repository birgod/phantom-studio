#include "PhWhisperSettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhWhisperSettings>("WhisperSettings")
      .module("Whisper")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .property("modelPath", &PhWhisperSettings::modelPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Whisper models (*.bin)")
      .meta(PhMeta::Description,
            "The ggml Whisper model to use (ggml-base.bin, ggml-small.bin, "
            "...). The other models in its folder are offered too. Falls back "
            "to the PHANTOM_WHISPER_MODEL environment variable when empty.")
      .property("vadModelPath", &PhWhisperSettings::vadModelPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Silero VAD models (*.bin)")
      .meta(
          PhMeta::Description,
          "The ggml Silero model a Voice Activity node uses when its detector "
          "is Whisper (ggml-silero-v5.1.2.bin). Empty finds one beside the "
          "Whisper model; then the PHANTOM_WHISPER_VAD_MODEL environment "
          "variable.")
      .property("threads", &PhWhisperSettings::threads)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "CPU threads to transcribe with. 0 picks for this machine.");
}
