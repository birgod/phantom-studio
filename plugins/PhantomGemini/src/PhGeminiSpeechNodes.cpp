#include "PhGeminiSpeechNodes.hpp"

#include <ai/PhAiOptions.hpp>
#include <reflection/PhReflection.hpp>
#include "PhGeminiApi.hpp"

namespace {
class Voice : public PhSpeechSynthesizer {
private:
  PhGeminiProtocol::Speech _speech;

public:
  explicit Voice(PhGeminiProtocol::Speech speech)
      : _speech(std::move(speech)) {}

  PhAiResponse synthesize(const std::string &text,
                          const AudioCallback &onAudio) override {
    PhGeminiProtocol::Speech speech = _speech;
    speech.text = text;
    return PhGeminiApi::speak(speech, onAudio);
  }
};

class Ears : public PhTranscriber {
private:
  PhGeminiProtocol::Transcription _transcription;

public:
  explicit Ears(PhGeminiProtocol::Transcription transcription)
      : _transcription(std::move(transcription)) {}

  PhAiResponse transcribe(std::span<const float> samples,
                          int sampleRate) override {
    return PhGeminiApi::transcribe(samples, sampleRate, _transcription);
  }
};
} // namespace

#define PH_GEMINI_SETTER(NODE, MEMBER, FIELD, NAME, SETTER)                    \
  void NODE::SETTER(const std::string &value) {                                \
    if (MEMBER.FIELD == value)                                                 \
      return;                                                                  \
    MEMBER.FIELD = value;                                                      \
    notifyPropertyChanged(NAME);                                               \
  }

PhGeminiVoiceNode::PhGeminiVoiceNode() { setName("Gemini Voice"); }

PH_GEMINI_SETTER(PhGeminiVoiceNode, _speech, model, "model", setModel)
PH_GEMINI_SETTER(PhGeminiVoiceNode, _speech, voice, "voice", setVoice)
PH_GEMINI_SETTER(PhGeminiVoiceNode, _speech, instructions, "instructions",
                 setInstructions)

std::string PhGeminiVoiceNode::modelOptions() const {
  return phAiListOptions(PhGeminiProtocol::speechModels(), _speech.model);
}

std::string PhGeminiVoiceNode::voiceOptions() const {
  return phAiVoiceOptions(PhGeminiProtocol::speechVoices(), _speech.voice);
}

std::shared_ptr<PhSpeechSynthesizer> PhGeminiVoiceNode::synthesizer() const {
  return std::make_shared<Voice>(_speech);
}

PhGeminiTranscriberNode::PhGeminiTranscriberNode() {
  setName("Gemini Transcriber");
}

PH_GEMINI_SETTER(PhGeminiTranscriberNode, _transcription, model, "model",
                 setModel)
PH_GEMINI_SETTER(PhGeminiTranscriberNode, _transcription, language, "language",
                 setLanguage)
PH_GEMINI_SETTER(PhGeminiTranscriberNode, _transcription, prompt, "hints",
                 setHints)
#undef PH_GEMINI_SETTER

std::string PhGeminiTranscriberNode::modelOptions() const {
  return phAiListOptions(PhGeminiApi::models(), _transcription.model);
}

std::shared_ptr<PhTranscriber> PhGeminiTranscriberNode::transcriber() const {
  return std::make_shared<Ears>(_transcription);
}

PH_REGISTRATION {
  PhType<PhGeminiVoiceNode>("GeminiVoiceNode")
      .module("Gemini")
      .constructor<>()
      .base_class<PhVoiceNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Gemini Voice"))
      .type_meta(PhMeta::Description,
                 "A Gemini voice (the Interactions API): wire `voice` to a "
                 "Text to Speech node.")
      .method("modelOptions", &PhGeminiVoiceNode::modelOptions)
      .meta(PhMeta::ReadOnly, true)
      .method("voiceOptions", &PhGeminiVoiceNode::voiceOptions)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "model", [](const PhGeminiVoiceNode &n) { return n.model(); },
          [](PhGeminiVoiceNode &n, const std::string &v) { n.setModel(v); })
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description, "The model that speaks.")
      .property(
          "voice", [](const PhGeminiVoiceNode &n) { return n.voice(); },
          [](PhGeminiVoiceNode &n, const std::string &v) { n.setVoice(v); })
      .meta(PhMeta::OptionsMethod, "voiceOptions")
      .meta(PhMeta::Description,
            "Who speaks: one of the prebuilt voices. Each speaks every "
            "language it is given.")
      .property(
          "instructions",
          [](const PhGeminiVoiceNode &n) { return n.instructions(); },
          [](PhGeminiVoiceNode &n, const std::string &v) {
            n.setInstructions(v);
          })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "How to say it, as a style: \"cheerfully\", \"whispering\", "
            "\"slowly\". Never read out.");

  PhType<PhGeminiTranscriberNode>("GeminiTranscriberNode")
      .module("Gemini")
      .constructor<>()
      .base_class<PhTranscriberNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("Gemini Transcriber"))
      .type_meta(PhMeta::Description,
                 "Gemini listening (generateContent with the recording): wire "
                 "`transcriber` to a Speech to Text node.")
      .method("modelOptions", &PhGeminiTranscriberNode::modelOptions)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "model", [](const PhGeminiTranscriberNode &n) { return n.model(); },
          [](PhGeminiTranscriberNode &n, const std::string &v) {
            n.setModel(v);
          })
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "The model that listens; Default is the Gemini settings' model.")
      .property(
          "language",
          [](const PhGeminiTranscriberNode &n) { return n.language(); },
          [](PhGeminiTranscriberNode &n, const std::string &v) {
            n.setLanguage(v);
          })
      .meta(PhMeta::Description,
            "The spoken language as ISO-639-1 (\"ja\", \"en\"); empty lets "
            "the model tell.")
      .property(
          "hints", [](const PhGeminiTranscriberNode &n) { return n.hints(); },
          [](PhGeminiTranscriberNode &n, const std::string &v) {
            n.setHints(v);
          })
      .meta(PhMeta::Description,
            "Words to expect -- names, jargon -- so they are spelled right.");
}
