#pragma once

#include <ai/PhSpeech.hpp>
#include <resource/ai/PhAiModelResource.hpp>

#include <string>
#include <vector>

// A VOICEVOX voice model (.vvm), imported into the project or referenced
// where VOICEVOX's downloader put it. Each holds a few characters' styles: a
// Text to Speech node names one as its model and speaks in its styles, and
// the provider loads the file the first time one of them speaks.
//
// The characters have their own terms of use (and want crediting, "VOICEVOX:
// <character>"): a project carrying a copy is a project handing them on.
class PhVoicevoxModelResource : public PhAiModelResource {
private:
  std::vector<PhAiVoice> _voices;
  std::string _error;

public:
  const std::vector<PhAiVoice> &voices() const { return _voices; }
  // The voices by name, or why there are none.
  std::string voiceNames() const;

protected:
  void sourceChanged() override;
};
