#pragma once

#include <core/PhRef.hpp>
#include <scene/graph/nodes/ai/PhTranscriberNode.hpp>
#include "PhWhisperModelResource.hpp"
#include "PhWhisperRuntime.hpp"

// whisper.cpp on this machine, for a Speech to Text node: a Whisper model
// asset of the project, and hints.
class PhWhisperTranscriberNode : public PhTranscriberNode {
private:
  PhRef<PhWhisperModelResource> _model;
  PhWhisperTranscription _transcription;

public:
  PhWhisperTranscriberNode();

  // Empty is the default: the Whisper settings' model, then the project's
  // first.
  PhRef<PhWhisperModelResource> model() const { return _model; }
  void setModel(PhRef<PhWhisperModelResource> model);
  const std::string &language() const { return _transcription.language; }
  void setLanguage(const std::string &language);
  const std::string &hints() const { return _transcription.prompt; }
  void setHints(const std::string &hints);
  bool fitContext() const { return _transcription.fitContext; }
  void setFitContext(bool fit);

  std::string modelChoices() const;

  std::shared_ptr<PhTranscriber> transcriber() const override;
};
