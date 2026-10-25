#include "PhWhisperTranscriberNode.hpp"
#include <PhAiChoices.hpp>
#include <PhAssetServer.hpp>
#include <PhEngine.hpp>
#include <PhReflection.hpp>

namespace {
class Ears : public PhTranscriber {
private:
  std::shared_ptr<PhWhisperProvider> _whisper;
  PhWhisperTranscription _transcription;

public:
  Ears(std::shared_ptr<PhWhisperProvider> whisper,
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

void PhWhisperTranscriberNode::setModel(
    PhSharedRef<PhWhisperModelResource> model) {
  if (_model.shared() == model.shared())
    return;
  _model = model;
  _transcription.model = _model ? _model->getId() : std::string();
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

std::string PhWhisperTranscriberNode::modelChoices() const {
  // The default may be a path (the settings'); only assets can be chosen.
  const auto models = PhWhisperProvider::shared()->transcriptionModels();
  std::string choices = "\tDefault";
  if (!models.empty())
    choices += " (" + phAiModelLabel(models.front()) + ")";
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  for (const auto &model : models)
    if (assets && assets->getById(model))
      choices += "\n" + model + "\t" + phAiModelLabel(model);
  return choices;
}

std::shared_ptr<PhTranscriber> PhWhisperTranscriberNode::transcriber() const {
  return std::make_shared<Ears>(PhWhisperProvider::shared(), _transcription);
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
      .method("modelChoices", &PhWhisperTranscriberNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property("model", &PhWhisperTranscriberNode::model,
                &PhWhisperTranscriberNode::setModel)
      .meta("options_method", "modelChoices")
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
            "Words to expect -- names, jargon -- so they are spelled right.");
}
