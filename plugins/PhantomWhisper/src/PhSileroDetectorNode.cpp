#include "PhSileroDetectorNode.hpp"

#include <core/PhObjectMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhWhisperRuntime.hpp"

PhSileroDetectorNode::PhSileroDetectorNode() { setName("Silero Detector"); }

void PhSileroDetectorNode::setModel(PhRef<PhWhisperModelResource> model) {
  if (_model.shared() == model.shared())
    return;
  _model = model;
  detectorChanged();
  notifyPropertyChanged("model");
}

std::string PhSileroDetectorNode::modelOptions() const {
  return phWhisperModelOptions(
      PhWhisperRuntime::shared()->voiceDetectorModels());
}

std::unique_ptr<PhVoiceDetector>
PhSileroDetectorNode::createDetector(std::string &error) const {
  return PhWhisperRuntime::shared()->createVoiceDetector(
      _model ? _model->id() : std::string(), error);
}

PH_REGISTRATION {
  PhType<PhSileroDetectorNode>("SileroDetectorNode")
      .module("Whisper")
      .constructor<>()
      .base_class<PhVoiceDetectorNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::Label, "Silero Detector")
      .type_meta(PhMeta::Description,
                 "Silero on this machine (whisper.cpp): tells speech from "
                 "noise. Wire `detector` to a Voice Activity node.")
      .method("modelOptions", &PhSileroDetectorNode::modelOptions)
      .meta(PhMeta::ReadOnly)
      .property("model", &PhSileroDetectorNode::model,
                &PhSileroDetectorNode::setModel)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "The Silero model: a ggml model asset of the project "
            "(ggml-silero-v5.1.2.bin). Empty is the Whisper settings' model, "
            "then the project's first.");
}
