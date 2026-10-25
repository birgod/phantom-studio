#pragma once

#include "PhWhisperModelResource.hpp"
#include <PhRef.hpp>
#include <PhVoiceDetectorNode.hpp>

// Silero on this machine (whisper.cpp), for a Voice Activity node: a network
// that tells speech from noise, from a Silero model asset of the project.
class PhSileroDetectorNode : public PhVoiceDetectorNode {
private:
  PhSharedRef<PhWhisperModelResource> _model;

public:
  PhSileroDetectorNode();

  // Empty is the default: the Whisper settings' Silero model, then the
  // project's first.
  PhSharedRef<PhWhisperModelResource> model() const { return _model; }
  void setModel(PhSharedRef<PhWhisperModelResource> model);

  std::string modelChoices() const;

  std::unique_ptr<PhVoiceDetector>
  createDetector(std::string &error) const override;
};
