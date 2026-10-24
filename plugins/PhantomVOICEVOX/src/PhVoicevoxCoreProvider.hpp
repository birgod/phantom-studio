#pragma once

#include <PhAiProvider.hpp>
#include <memory>
#include <string>

// Speaks with VOICEVOX CORE in this process: no app to start, and the sound
// streams -- each sentence is rendered a fraction of a second at a time, so
// the first of it is heard before the rest is made.
//
// What it needs, besides the bundled dictionary: the VOICEVOX ONNX Runtime
// and the voice models (.vvm), which VOICEVOX's downloader fetches under
// their own terms. The voices are every style of every .vvm the project has
// as an asset, then of the downloader's models/vvms; a model is loaded the
// first time one of its voices speaks (or is got ready).
class PhVoicevoxCoreProvider : public PhAiProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoicevoxCoreProvider();
  ~PhVoicevoxCoreProvider() override;

  std::string name() const override { return "voicevox"; }
  std::string displayName() const override { return "VOICEVOX"; }
  bool supportsChat() const override { return false; }
  bool supportsSpeech() const override { return true; }
  bool modelsAreLocal() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override;

  std::vector<PhAiVoice> speechVoices(const std::string &model) const override;
  PhAiSpeechControls speechControls() const override;
  void prepareSpeech(const std::string &model,
                     const std::string &voice) override;
  PhAiResponse synthesize(const PhAiSpeechRequest &request,
                          const SpeechCallback &onAudio) override;

  // The dictionary: the bundle's, unless one is given here.
  void setDictionaryDirectory(const std::string &directory);
};
