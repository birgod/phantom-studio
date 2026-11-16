#include "PhVoicevoxSettings.hpp"

#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhVoicevoxSettings>("VoicevoxSettings")
      .module("VOICEVOX")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "AI")
      .begin_enum<PhVoicevoxSettings::Acceleration>("VoicevoxAcceleration")
      .value("Auto", PhVoicevoxSettings::Acceleration::Auto)
      .value("CPU", PhVoicevoxSettings::Acceleration::Cpu)
      .value("GPU", PhVoicevoxSettings::Acceleration::Gpu)
      .end_enum()
      .property("engineUrl", &PhVoicevoxSettings::engineUrl)
      .meta(PhMeta::Description,
            "VOICEVOX API: the running engine (or one with the same API: "
            "AivisSpeech is http://127.0.0.1:10101).")
      .property("onnxruntime", &PhVoicevoxSettings::onnxruntime)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(
          PhMeta::Description,
          "VOICEVOX CORE: a VOICEVOX ONNX Runtime to run the voices on instead "
          "of the plugin's CPU build -- the folder VOICEVOX's downloader "
          "made (voicevox_core) for the GPU, or the library itself. Read "
          "once per run.")
      .property(
          "acceleration",
          [](const PhVoicevoxSettings &s) {
            return static_cast<int>(s.acceleration);
          },
          [](PhVoicevoxSettings &s, int v) {
            s.acceleration = static_cast<PhVoicevoxSettings::Acceleration>(v);
          })
      .meta(PhMeta::Enum, "VoicevoxAcceleration")
      .meta(PhMeta::Description,
            "VOICEVOX CORE: where the voices run. GPU needs the downloader's "
            "CUDA "
            "or DirectML runtime, set as the ONNX Runtime above.")
      .property("cpuThreads", &PhVoicevoxSettings::cpuThreads)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description,
            "VOICEVOX CORE: threads on the CPU. 0: a quarter of this "
            "machine's, so the scenes keep their frame rate.");
}
