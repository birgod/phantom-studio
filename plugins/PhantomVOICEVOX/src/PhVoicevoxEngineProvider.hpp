#pragma once

#include <PhAiProvider.hpp>
#include <string>

// Speaks through a VOICEVOX engine already running on this machine or the
// network (the VOICEVOX app starts one): GET /speakers for the voices,
// POST /audio_query then /synthesis for each sentence. Starting the engine is
// the person's business; when it is not there, the voices are none and a
// sentence fails saying where it was looked for.
class PhVoicevoxEngineProvider : public PhAiProvider {
public:
  std::string name() const override { return "voicevox-engine"; }
  std::string displayName() const override { return "VOICEVOX Engine"; }
  bool supportsChat() const override { return false; }
  bool supportsSpeech() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override;

  std::vector<PhAiVoice> speechVoices(const std::string &model) const override;
  PhAiSpeechControls speechControls() const override;
  void prepareSpeech(const std::string &model,
                     const std::string &voice) override;
  PhAiResponse synthesize(const PhAiSpeechRequest &request,
                          const SpeechCallback &onAudio) override;

  // The engine's address: the setting, unless one is given here.
  void setEngineUrl(const std::string &url) { _engineUrl = url; }
  std::string engineUrl() const;

private:
  std::string _engineUrl;
};
