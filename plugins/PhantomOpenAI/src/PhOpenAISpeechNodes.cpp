#include "PhOpenAISpeechNodes.hpp"

#include <ai/PhAiOptions.hpp>
#include <reflection/PhReflection.hpp>
#include "PhOpenAIApi.hpp"

namespace {
class Voice : public PhSpeechSynthesizer {
private:
  PhOpenAIProtocol::Speech _speech;

public:
  explicit Voice(PhOpenAIProtocol::Speech speech)
      : _speech(std::move(speech)) {}

  PhAiResponse synthesize(const std::string &text,
                          const AudioCallback &onAudio) override {
    PhOpenAIProtocol::Speech speech = _speech;
    speech.text = text;
    return PhOpenAIApi::speak(speech, onAudio);
  }
};

class Ears : public PhTranscriber {
private:
  PhOpenAIProtocol::Transcription _transcription;

public:
  explicit Ears(PhOpenAIProtocol::Transcription transcription)
      : _transcription(std::move(transcription)) {}

  PhAiResponse transcribe(std::span<const float> samples,
                          int sampleRate) override {
    return PhOpenAIApi::transcribe(samples, sampleRate, _transcription);
  }
};
} // namespace

#define PH_OPENAI_SETTER(NODE, MEMBER, FIELD, NAME, SETTER, TYPE)              \
  void NODE::SETTER(TYPE value) {                                              \
    if (MEMBER.FIELD == value)                                                 \
      return;                                                                  \
    MEMBER.FIELD = value;                                                      \
    notifyPropertyChanged(NAME);                                               \
  }

PhOpenAIVoiceNode::PhOpenAIVoiceNode() { setName("OpenAI Voice"); }

PH_OPENAI_SETTER(PhOpenAIVoiceNode, _speech, model, "model", setModel,
                 const std::string &)
PH_OPENAI_SETTER(PhOpenAIVoiceNode, _speech, voice, "voice", setVoice,
                 const std::string &)
PH_OPENAI_SETTER(PhOpenAIVoiceNode, _speech, instructions, "instructions",
                 setInstructions, const std::string &)
PH_OPENAI_SETTER(PhOpenAIVoiceNode, _speech, speed, "speed", setSpeed, float)

std::string PhOpenAIVoiceNode::modelOptions() const {
  return phAiListOptions(PhOpenAIProtocol::speechModels(), _speech.model);
}

std::string PhOpenAIVoiceNode::voiceOptions() const {
  return phAiVoiceOptions(PhOpenAIProtocol::speechVoices(_speech.model),
                          _speech.voice);
}

bool PhOpenAIVoiceNode::takesInstructions() const {
  return _speech.model.rfind("tts-1", 0) != 0;
}

std::shared_ptr<PhSpeechSynthesizer> PhOpenAIVoiceNode::synthesizer() const {
  return std::make_shared<Voice>(_speech);
}

PhOpenAITranscriberNode::PhOpenAITranscriberNode() {
  setName("OpenAI Transcriber");
}

PH_OPENAI_SETTER(PhOpenAITranscriberNode, _transcription, model, "model",
                 setModel, const std::string &)
PH_OPENAI_SETTER(PhOpenAITranscriberNode, _transcription, language, "language",
                 setLanguage, const std::string &)
PH_OPENAI_SETTER(PhOpenAITranscriberNode, _transcription, prompt, "hints",
                 setHints, const std::string &)
#undef PH_OPENAI_SETTER

std::string PhOpenAITranscriberNode::modelOptions() const {
  return phAiListOptions(PhOpenAIProtocol::transcriptionModels(),
                         _transcription.model);
}

std::shared_ptr<PhTranscriber> PhOpenAITranscriberNode::transcriber() const {
  return std::make_shared<Ears>(_transcription);
}

PH_REGISTRATION {
  PhType<PhOpenAIVoiceNode>("OpenAIVoiceNode")
      .module("OpenAI")
      .constructor<>()
      .base_class<PhVoiceNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("OpenAI Voice"))
      .type_meta(PhMeta::Description,
                 "An OpenAI voice (/v1/audio/speech, or a server of the same "
                 "API): wire `voice` to a Text to Speech node.")
      .method("modelOptions", &PhOpenAIVoiceNode::modelOptions)
      .meta(PhMeta::ReadOnly, true)
      .method("voiceOptions", &PhOpenAIVoiceNode::voiceOptions)
      .meta(PhMeta::ReadOnly, true)
      .readonly_property("takesInstructions",
                         &PhOpenAIVoiceNode::takesInstructions)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "model", [](const PhOpenAIVoiceNode &n) { return n.model(); },
          [](PhOpenAIVoiceNode &n, const std::string &v) { n.setModel(v); })
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description, "The model that speaks.")
      .property(
          "voice", [](const PhOpenAIVoiceNode &n) { return n.voice(); },
          [](PhOpenAIVoiceNode &n, const std::string &v) { n.setVoice(v); })
      .meta(PhMeta::OptionsMethod, "voiceOptions")
      .meta(PhMeta::Description,
            "Who speaks: one of the model's voices. Another server's are "
            "typed in.")
      .property(
          "instructions",
          [](const PhOpenAIVoiceNode &n) { return n.instructions(); },
          [](PhOpenAIVoiceNode &n, const std::string &v) {
            n.setInstructions(v);
          })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::EditorVisibleWhen, "takesInstructions")
      .meta(PhMeta::Description,
            "How to say it, in words: \"cheerfully\", \"whispering\".")
      .property(
          "speed", [](const PhOpenAIVoiceNode &n) { return n.speed(); },
          [](PhOpenAIVoiceNode &n, float v) { n.setSpeed(v); })
      .meta(PhMeta::Min, 0.25)
      .meta(PhMeta::Max, 4.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "1 is as fast as the voice speaks.");

  PhType<PhOpenAITranscriberNode>("OpenAITranscriberNode")
      .module("OpenAI")
      .constructor<>()
      .base_class<PhTranscriberNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("OpenAI Transcriber"))
      .type_meta(PhMeta::Description,
                 "OpenAI's transcription (/v1/audio/transcriptions): wire "
                 "`transcriber` to a Speech to Text node.")
      .method("modelOptions", &PhOpenAITranscriberNode::modelOptions)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "model", [](const PhOpenAITranscriberNode &n) { return n.model(); },
          [](PhOpenAITranscriberNode &n, const std::string &v) {
            n.setModel(v);
          })
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description, "The model that transcribes.")
      .property(
          "language",
          [](const PhOpenAITranscriberNode &n) { return n.language(); },
          [](PhOpenAITranscriberNode &n, const std::string &v) {
            n.setLanguage(v);
          })
      .meta(PhMeta::Description,
            "The spoken language as ISO-639-1 (\"ja\", \"en\"); empty lets "
            "the model tell.")
      .property(
          "hints", [](const PhOpenAITranscriberNode &n) { return n.hints(); },
          [](PhOpenAITranscriberNode &n, const std::string &v) {
            n.setHints(v);
          })
      .meta(PhMeta::Description,
            "Words to expect -- names, jargon -- so they are spelled right.");
}
