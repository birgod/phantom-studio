#pragma once

#include <ai/PhSpeech.hpp>
#include "PhVoicevoxQuery.hpp"

#include <string>
#include <vector>

// A VOICEVOX engine already running on this machine or the network (the
// VOICEVOX app starts one), through its HTTP API: GET /speakers for the
// voices, POST /audio_query then /synthesis for each sentence. Starting the
// engine is the person's business; when it is not there, the voices are none
// and a sentence fails saying where it was looked for. A value: a voice holds
// a copy for what it says.
class PhVoicevoxApi {
public:
  // The engine's address: the setting, unless one is given here.
  void setEngineUrl(const std::string &url) { _engineUrl = url; }
  std::string engineUrl() const;

  // Asks the engine; nothing when it is not running.
  std::vector<PhAiVoice> voices() const;
  // Has the engine load `voice` (empty = its first), so the first thing said
  // does not wait. Blocking.
  void prepare(const std::string &voice) const;
  PhAiResponse
  synthesize(const PhVoicevoxSpeech &speech,
             const PhSpeechSynthesizer::AudioCallback &onAudio) const;

private:
  std::string _engineUrl;
};
