#include "PhVoicevoxSettings.hpp"
#include <PhReflection.hpp>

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
            "VOICEVOX Engine: the running engine (or one with the same API: "
            "AivisSpeech is http://127.0.0.1:10101).")
      .property("directory", &PhVoicevoxSettings::directory)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "VOICEVOX: the folder VOICEVOX's downloader made (voicevox_core). "
            "Its ONNX Runtime runs the voices, and its models/vvms are "
            "offered beside the project's .vvm assets.")
      .property("onnxruntime", &PhVoicevoxSettings::onnxruntime)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "VOICEVOX: the VOICEVOX ONNX Runtime library, when it is not in "
            "the folder above. Read once per run.")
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
            "VOICEVOX: where the voices run. GPU needs the CUDA or DirectML "
            "runtime from the downloader.")
      .property("cpuThreads", &PhVoicevoxSettings::cpuThreads)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description,
            "VOICEVOX: threads on the CPU; 0 lets it choose.");
}
