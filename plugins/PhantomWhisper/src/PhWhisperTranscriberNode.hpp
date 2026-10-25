#pragma once

#include "PhWhisperModelResource.hpp"
#include "PhWhisperProvider.hpp"
#include <PhRef.hpp>
#include <PhTranscriberNode.hpp>

// whisper.cpp on this machine, for a Speech to Text node: a Whisper model
// asset of the project, and hints.
class PhWhisperTranscriberNode : public PhTranscriberNode {
private:
  PhSharedRef<PhWhisperModelResource> _model;
  PhWhisperTranscription _transcription;

public:
  PhWhisperTranscriberNode();

  // Empty is the default: the Whisper settings' model, then the project's
  // first.
  PhSharedRef<PhWhisperModelResource> model() const { return _model; }
  void setModel(PhSharedRef<PhWhisperModelResource> model);
  const std::string &language() const { return _transcription.language; }
  void setLanguage(const std::string &language);
  const std::string &hints() const { return _transcription.prompt; }
  void setHints(const std::string &hints);

  std::string modelChoices() const;

  std::shared_ptr<PhTranscriber> transcriber() const override;
};
