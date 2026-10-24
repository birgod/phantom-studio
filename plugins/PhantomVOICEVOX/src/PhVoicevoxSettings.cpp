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
      .property("engineUrl", &PhVoicevoxSettings::engineUrl)
      .meta(PhMeta::Description,
            "The running VOICEVOX engine (or one with the same API: "
            "AivisSpeech is http://127.0.0.1:10101).");
}
