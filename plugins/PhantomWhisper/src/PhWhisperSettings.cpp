#include "PhWhisperSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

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
            "The Whisper model a Whisper Transcriber node uses when its model "
            "is Default (ggml-base.bin, ggml-small.bin, ...). Empty: the "
            "PHANTOM_WHISPER_MODEL environment variable, then the project's "
            "first Whisper model asset. A model imported into the project "
            "travels with it; this one stays on this computer.")
      .property("vadModelPath", &PhWhisperSettings::vadModelPath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Silero VAD models (*.bin)")
      .meta(PhMeta::Description,
            "The Silero model a Silero Detector node uses when its model is "
            "Default (ggml-silero-v5.1.2.bin). Empty: the "
            "PHANTOM_WHISPER_VAD_MODEL environment variable, then the "
            "project's first Silero model asset.")
      .property("threads", &PhWhisperSettings::threads)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "CPU threads to transcribe with. 0: a quarter of this machine's, "
            "so the scenes keep their frame rate.");
}
