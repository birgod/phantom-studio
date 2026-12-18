#include "PhWhisperTranscriberNode.hpp"

#include <reflection/PhReflection.hpp>

namespace {
class Ears : public PhTranscriber {
private:
  std::shared_ptr<PhWhisperRuntime> _whisper;
  PhWhisperTranscription _transcription;

public:
  Ears(std::shared_ptr<PhWhisperRuntime> whisper,
       PhWhisperTranscription transcription)
      : _whisper(std::move(whisper)), _transcription(std::move(transcription)) {
  }

  PhAiResponse transcribe(std::span<const float> samples,
                          int sampleRate) override {
    return _whisper->transcribe(samples, sampleRate, _transcription);
  }
};
} // namespace

PhWhisperTranscriberNode::PhWhisperTranscriberNode() {
  setName("Whisper Transcriber");
}

void PhWhisperTranscriberNode::setModel(PhRef<PhWhisperModelResource> model) {
  if (_model.shared() == model.shared())
    return;
  _model = model;
  _transcription.model = _model ? _model->id() : std::string();
  notifyPropertyChanged("model");
}

void PhWhisperTranscriberNode::setLanguage(const std::string &language) {
  if (_transcription.language == language)
    return;
  _transcription.language = language;
  notifyPropertyChanged("language");
}

void PhWhisperTranscriberNode::setHints(const std::string &hints) {
  if (_transcription.prompt == hints)
    return;
  _transcription.prompt = hints;
  notifyPropertyChanged("hints");
}

void PhWhisperTranscriberNode::setFitContext(bool fit) {
  if (_transcription.fitContext == fit)
    return;
  _transcription.fitContext = fit;
  notifyPropertyChanged("fitContext");
}

std::string PhWhisperTranscriberNode::modelOptions() const {
  return phWhisperModelOptions(
      PhWhisperRuntime::shared()->transcriptionModels());
}

std::shared_ptr<PhTranscriber> PhWhisperTranscriberNode::transcriber() const {
  return std::make_shared<Ears>(PhWhisperRuntime::shared(), _transcription);
}

PH_REGISTRATION {
  PhType<PhWhisperTranscriberNode>("WhisperTranscriberNode")
      .module("Whisper")
      .constructor<>()
      .base_class<PhTranscriberNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Whisper Transcriber"))
      .type_meta(PhMeta::Description,
                 "Whisper on this machine (whisper.cpp, the CPU): wire "
                 "`transcriber` to a Speech to Text node.")
      .method("modelOptions", &PhWhisperTranscriberNode::modelOptions)
      .meta(PhMeta::ReadOnly, true)
      .property("model", &PhWhisperTranscriberNode::model,
                &PhWhisperTranscriberNode::setModel)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "The Whisper model: a ggml model asset of the project. Empty is "
            "the Whisper settings' model, then the project's first.")
      .property(
          "language",
          [](const PhWhisperTranscriberNode &n) { return n.language(); },
          [](PhWhisperTranscriberNode &n, const std::string &v) {
            n.setLanguage(v);
          })
      .meta(PhMeta::Description,
            "The spoken language as ISO-639-1 (\"ja\", \"en\"); empty lets "
            "the model tell.")
      .property(
          "hints", [](const PhWhisperTranscriberNode &n) { return n.hints(); },
          [](PhWhisperTranscriberNode &n, const std::string &v) {
            n.setHints(v);
          })
      .meta(PhMeta::Description,
            "Words to expect -- names, jargon -- so they are spelled right.")
      .property(
          "fitContext",
          [](const PhWhisperTranscriberNode &n) { return n.fitContext(); },
          [](PhWhisperTranscriberNode &n, bool v) { n.setFitContext(v); })
      .meta(PhMeta::Description,
            "Listen only as far as the recording goes, not Whisper's 30 s "
            "window: short phrases (spoken commands) are transcribed many "
            "times faster, a little less surely.");
}
