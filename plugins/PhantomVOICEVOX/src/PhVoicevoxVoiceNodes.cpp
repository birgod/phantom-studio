#include "PhVoicevoxVoiceNodes.hpp"

#include <ai/PhAiOptions.hpp>
#include <graph/PhGraphRepublisher.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/ai/PhAiModelResource.hpp>
#include "PhVoicevoxApi.hpp"
#include "PhVoicevoxCoreRuntime.hpp"
#include "PhVoicevoxSpeakers.hpp"

namespace {
class CoreVoice : public PhSpeechSynthesizer {
private:
  std::shared_ptr<PhVoicevoxCoreRuntime> _core;
  PhVoicevoxSpeech _speech;

public:
  CoreVoice(std::shared_ptr<PhVoicevoxCoreRuntime> core,
            PhVoicevoxSpeech speech)
      : _core(std::move(core)), _speech(std::move(speech)) {}

  PhAiResponse synthesize(const std::string &text,
                          const AudioCallback &onAudio) override {
    PhVoicevoxSpeech speech = _speech;
    speech.text = text;
    return _core->synthesize(speech, onAudio);
  }
  void prepare() override { _core->prepare(_speech.model, _speech.voice); }
};

class ApiVoice : public PhSpeechSynthesizer {
private:
  PhVoicevoxApi _api;
  PhVoicevoxSpeech _speech;

public:
  explicit ApiVoice(PhVoicevoxSpeech speech) : _speech(std::move(speech)) {}

  PhAiResponse synthesize(const std::string &text,
                          const AudioCallback &onAudio) override {
    PhVoicevoxSpeech speech = _speech;
    speech.text = text;
    return _api.synthesize(speech, onAudio);
  }
  void prepare() override { _api.prepare(_speech.voice); }
};
} // namespace

#define PH_VOICEVOX_SETTER(TYPE, FIELD, SETTER)                                \
  void PhVoicevoxVoiceNode::SETTER(TYPE value) {                               \
    if (_speech.FIELD == value)                                                \
      return;                                                                  \
    _speech.FIELD = value;                                                     \
    notifyPropertyChanged(#FIELD);                                             \
  }
PH_VOICEVOX_SETTER(const std::string &, voice, setVoice)
PH_VOICEVOX_SETTER(float, speed, setSpeed)
PH_VOICEVOX_SETTER(float, pitch, setPitch)
PH_VOICEVOX_SETTER(float, intonation, setIntonation)
PH_VOICEVOX_SETTER(float, volume, setVolume)
PH_VOICEVOX_SETTER(float, prePhonemeLength, setPrePhonemeLength)
PH_VOICEVOX_SETTER(float, postPhonemeLength, setPostPhonemeLength)
#undef PH_VOICEVOX_SETTER

PhVoicevoxCoreVoiceNode::PhVoicevoxCoreVoiceNode() {
  setName("VOICEVOX CORE Voice");
}

void PhVoicevoxCoreVoiceNode::setModel(PhRef<PhVoicevoxModelResource> model) {
  if (_model.shared() == model.shared())
    return;
  _model = model;
  _speech.model = _model ? _model->id() : std::string();
  notifyPropertyChanged("model");
}

std::string PhVoicevoxCoreVoiceNode::modelOptions() const {
  const auto models = phAiModelAssets("VoicevoxModelResource");
  std::string choices = "\tDefault";
  if (!models.empty())
    choices += " (" + phAiModelLabel(models.front()) + ")";
  for (const auto &model : models)
    choices += "\n" + model + "\t" + phAiModelLabel(model);
  return choices;
}

std::string PhVoicevoxCoreVoiceNode::voiceOptions() const {
  return phAiVoiceOptions(
      PhVoicevoxCoreRuntime::shared()->voices(_speech.model), _speech.voice);
}

std::shared_ptr<PhSpeechSynthesizer>
PhVoicevoxCoreVoiceNode::synthesizer() const {
  return std::make_shared<CoreVoice>(PhVoicevoxCoreRuntime::shared(), _speech);
}

PhVoicevoxApiVoiceNode::PhVoicevoxApiVoiceNode() {
  setName("VOICEVOX API Voice");
}

std::string PhVoicevoxApiVoiceNode::voiceOptions() const {
  return phAiVoiceOptions(PhVoicevoxSpeakers::known(PhVoicevoxApi().engineUrl(),
                                                    phGraphRepublisher(*this)),
                          _speech.voice);
}

std::shared_ptr<PhSpeechSynthesizer>
PhVoicevoxApiVoiceNode::synthesizer() const {
  return std::make_shared<ApiVoice>(_speech);
}

PH_REGISTRATION {
  PhType<PhVoicevoxVoiceNode>("VoicevoxVoiceNode")
      .module("VOICEVOX")
      .base_class<PhVoiceNode>()
      .method("voiceOptions", &PhVoicevoxVoiceNode::voiceOptions)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "voice", [](const PhVoicevoxVoiceNode &n) { return n.voice(); },
          [](PhVoicevoxVoiceNode &n, const std::string &v) { n.setVoice(v); })
      .meta(PhMeta::OptionsMethod, "voiceOptions")
      .meta(PhMeta::Description,
            "Who speaks: a character's style. Default is the first. Each "
            "character has its own terms; credit it as \"VOICEVOX: "
            "<character>\".")
      .property(
          "speed", [](const PhVoicevoxVoiceNode &n) { return n.speed(); },
          [](PhVoicevoxVoiceNode &n, float v) { n.setSpeed(v); })
      .meta(PhMeta::Min, 0.5)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "1 is as fast as the voice speaks.")
      .property(
          "pitch", [](const PhVoicevoxVoiceNode &n) { return n.pitch(); },
          [](PhVoicevoxVoiceNode &n, float v) { n.setPitch(v); })
      .meta(PhMeta::Unit, "semitones")
      .meta(PhMeta::Min, -12.0)
      .meta(PhMeta::Max, 12.0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description, "Semitones up or down from the voice's.")
      .property(
          "intonation",
          [](const PhVoicevoxVoiceNode &n) { return n.intonation(); },
          [](PhVoicevoxVoiceNode &n, float v) { n.setIntonation(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much the pitch moves: 0 is flat, 1 as the voice has it.")
      .property(
          "volume", [](const PhVoicevoxVoiceNode &n) { return n.volume(); },
          [](PhVoicevoxVoiceNode &n, float v) { n.setVolume(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "1 is as loud as the voice speaks.")
      .property(
          "prePhonemeLength",
          [](const PhVoicevoxVoiceNode &n) { return n.prePhonemeLength(); },
          [](PhVoicevoxVoiceNode &n, float v) { n.setPrePhonemeLength(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.5)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Seconds of silence before each sentence.")
      .property(
          "postPhonemeLength",
          [](const PhVoicevoxVoiceNode &n) { return n.postPhonemeLength(); },
          [](PhVoicevoxVoiceNode &n, float v) { n.setPostPhonemeLength(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.5)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "Seconds of silence after each sentence.");

  PhType<PhVoicevoxCoreVoiceNode>("VoicevoxCoreVoiceNode")
      .module("VOICEVOX")
      .constructor<>()
      .base_class<PhVoicevoxVoiceNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("VOICEVOX CORE Voice"))
      .type_meta(PhMeta::Description,
                 "A VOICEVOX voice made in this process (VOICEVOX CORE), "
                 "from a .vvm asset: wire `voice` to a Text to Speech node.")
      .method("modelOptions", &PhVoicevoxCoreVoiceNode::modelOptions)
      .meta(PhMeta::ReadOnly, true)
      .property("model", &PhVoicevoxCoreVoiceNode::model,
                &PhVoicevoxCoreVoiceNode::setModel)
      .meta(PhMeta::NoLease, true)
      .meta(PhMeta::OptionsMethod, "modelOptions")
      .meta(PhMeta::Description,
            "The voice model: a .vvm asset of the project. Empty is the "
            "project's first.");

  PhType<PhVoicevoxApiVoiceNode>("VoicevoxApiVoiceNode")
      .module("VOICEVOX")
      .constructor<>()
      .base_class<PhVoicevoxVoiceNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta("label", std::string("VOICEVOX API Voice"))
      .type_meta(PhMeta::Description,
                 "A VOICEVOX voice made by a running engine (VOICEVOX API) at "
                 "the VOICEVOX settings' address: wire `voice` to a Text to "
                 "Speech node.");
}
