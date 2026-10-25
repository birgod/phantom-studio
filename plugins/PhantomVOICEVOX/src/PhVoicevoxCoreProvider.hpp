#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <string>

// Speaks with VOICEVOX CORE in this process: no app to start, and the sound
// streams -- each sentence is rendered a fraction of a second at a time, so
// the first of it is heard before the rest is made.
//
// The dictionary and the CPU build of the VOICEVOX ONNX Runtime ship in the
// bundle (the settings can name another runtime: a GPU one). What it needs
// besides is the voice models (.vvm), which carry their characters' terms:
// the project's .vvm assets, which a node names (Default is the first). Its
// voices are that model's styles, and it is loaded the first time one of them
// speaks (or is got ready).
class PhVoicevoxCoreProvider : public PhAiProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoicevoxCoreProvider();
  ~PhVoicevoxCoreProvider() override;

  std::string name() const override { return "voicevox-core"; }
  std::string displayName() const override { return "VOICEVOX CORE"; }
  bool supportsChat() const override { return false; }
  bool supportsSpeech() const override { return true; }
  bool modelsAreLocal() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override;

  std::vector<std::string> speechModelNames() const override;
  std::vector<PhAiVoice> speechVoices(const std::string &model) const override;
  PhAiSpeechControls speechControls() const override;
  void prepareSpeech(const std::string &model,
                     const std::string &voice) override;
  PhAiResponse synthesize(const PhAiSpeechRequest &request,
                          const SpeechCallback &onAudio) override;

  // The dictionary: the bundle's, unless one is given here.
  void setDictionaryDirectory(const std::string &directory);
};
