#pragma once

#include <PhSettings.hpp>
#include <string>

// Where the VOICEVOX engine runs. User scope: which machine has it running
// is this machine's fact, not the project's. Runtime domain: a headless
// graph speaks too.
class PhVoicevoxSettings : public PhSettings {
public:
  // Any engine that speaks the VOICEVOX API: AivisSpeech is :10101.
  std::string engineUrl = "http://127.0.0.1:50021";
};
