#pragma once

#include <core/PhRef.hpp>
#include <scene/graph/nodes/audio/PhVoiceDetectorNode.hpp>
#include "PhWhisperModelResource.hpp"

// Silero on this machine (whisper.cpp), for a Voice Activity node: a network
// that tells speech from noise, from a Silero model asset of the project.
class PhSileroDetectorNode : public PhVoiceDetectorNode {
private:
  PhRef<PhWhisperModelResource> _model;

public:
  PhSileroDetectorNode();

  // Empty is the default: the Whisper settings' Silero model, then the
  // project's first.
  PhRef<PhWhisperModelResource> model() const { return _model; }
  void setModel(PhRef<PhWhisperModelResource> model);

  std::string modelChoices() const;

  std::unique_ptr<PhVoiceDetector>
  createDetector(std::string &error) const override;
};
