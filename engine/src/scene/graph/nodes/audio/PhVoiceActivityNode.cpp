#include "PhVoiceActivityNode.hpp"
#include "PhAiChoices.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAudioBuffer.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhSpeechSegmenter.hpp"
#include "PhVoiceDetector.hpp"
#include <algorithm>
#include <deque>

namespace {
std::vector<float> monoOf(const PhAudioBuffer &block) {
  const int channels = std::max(1, block.channels());
  const auto &samples = block.samples();
  std::vector<float> mono(samples.size() / channels);
  for (size_t f = 0; f < mono.size(); ++f) {
    float mixed = 0;
    for (int c = 0; c < channels; ++c)
      mixed += samples[f * channels + c];
    mono[f] = mixed / channels;
  }
  return mono;
}

bool isTrue(const PhVariant &value) {
  if (!value.isValid())
    return false;
  const std::string text = value.toString();
  return text != "false" && text != "0" && !text.empty();
}
} // namespace

struct PhVoiceActivityNode::Impl {
  std::string detector;
  PhGraphAiModel model{PhGraphAiModel::List::VoiceDetector,
                       PhAiNeed::VoiceActivity};
  PhVoiceActivityMode mode = PhVoiceActivityMode::Voice;
  PhSpeechSegmenterParams params;

  std::unique_ptr<PhSpeechSegmenter> segmenter;
  bool rebuild = true;    // the detector or the mode changed
  std::string builtModel; // what the detector was made of
  std::string error;
  uint64_t seenRevision = 0;

  // Hold: what was recorded while `listen` was true.
  bool holding = false;
  PhSpeechSegmenter::Utterance held;

  // Finished, one put out per step so a listener sees each.
  std::deque<PhSpeechSegmenter::Utterance> finished;
  bool wasSpeaking = false;
  bool deaf = false; // told not to listen
};

PhVoiceActivityNode::PhVoiceActivityNode() : _impl(std::make_unique<Impl>()) {
  setName("Voice Activity");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addInput("listen", "bool");
  addOutput("utterance", "audio");
  addOutput("speaking", "bool");
  addOutput("probability", "number");
  addOutput("error", "string");
  addExecOutput("started");
  addExecOutput("ended");
}

PhVoiceActivityNode::~PhVoiceActivityNode() = default;

const std::string &PhVoiceActivityNode::detector() const {
  return _impl->detector;
}
void PhVoiceActivityNode::setDetector(const std::string &provider) {
  if (_impl->detector == provider)
    return;
  _impl->detector = provider;
  _impl->rebuild = true;
  notifyPropertyChanged("detector");
}

PhVoiceActivityMode PhVoiceActivityNode::mode() const { return _impl->mode; }
void PhVoiceActivityNode::setMode(PhVoiceActivityMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  _impl->rebuild = true;
  notifyPropertyChanged("mode");
}

float PhVoiceActivityNode::threshold() const { return _impl->params.threshold; }
void PhVoiceActivityNode::setThreshold(float threshold) {
  threshold = std::clamp(threshold, 0.0f, 1.0f);
  if (_impl->params.threshold == threshold)
    return;
  _impl->params.threshold = threshold;
  notifyPropertyChanged("threshold");
}

double PhVoiceActivityNode::minSpeech() const {
  return _impl->params.minSpeech;
}
void PhVoiceActivityNode::setMinSpeech(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->params.minSpeech == seconds)
    return;
  _impl->params.minSpeech = seconds;
  notifyPropertyChanged("minSpeech");
}

double PhVoiceActivityNode::silence() const { return _impl->params.silence; }
void PhVoiceActivityNode::setSilence(double seconds) {
  seconds = std::max(0.05, seconds);
  if (_impl->params.silence == seconds)
    return;
  _impl->params.silence = seconds;
  notifyPropertyChanged("silence");
}

double PhVoiceActivityNode::preRoll() const { return _impl->params.preRoll; }
void PhVoiceActivityNode::setPreRoll(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->params.preRoll == seconds)
    return;
  _impl->params.preRoll = seconds;
  notifyPropertyChanged("preRoll");
}

double PhVoiceActivityNode::maxSeconds() const {
  return _impl->params.maxSeconds;
}
void PhVoiceActivityNode::setMaxSeconds(double seconds) {
  seconds = std::max(1.0, seconds);
  if (_impl->params.maxSeconds == seconds)
    return;
  _impl->params.maxSeconds = seconds;
  notifyPropertyChanged("maxSeconds");
}

std::string PhVoiceActivityNode::detectorChoices() const {
  std::string choices = "\tBuilt-in (loudness)";
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>())
    for (const auto &name : server->getProviderNames())
      if (auto *provider = server->getProvider(name);
          provider && provider->can(PhAiNeed::VoiceActivity))
        choices += "\n" + name + "\t" + provider->displayName();
  if (!_impl->detector.empty() &&
      choices.find("\n" + _impl->detector + "\t") == std::string::npos)
    choices += "\n" + _impl->detector;
  return choices;
}

void PhVoiceActivityNode::onStart() {
  PhGraphNode::onStart();
  _impl->rebuild = true;
  _impl->holding = false;
  _impl->held = {};
  _impl->finished.clear();
  _impl->wasSpeaking = false;
  _impl->deaf = false;
}

void PhVoiceActivityNode::process() {
  auto &impl = *_impl;
  const std::string wanted = impl.model.request(impl.detector);
  if (impl.rebuild || wanted != impl.builtModel) {
    impl.rebuild = false;
    impl.builtModel = wanted;
    impl.error.clear();
    std::unique_ptr<PhVoiceDetector> detector;
    if (!impl.detector.empty()) {
      auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
      PhAiProvider *provider =
          server ? server->getProvider(impl.detector) : nullptr;
      if (provider && provider->can(PhAiNeed::VoiceActivity))
        detector = provider->createVoiceDetector(wanted);
      // Still hears, with the one that needs nothing, and says why.
      if (!detector)
        impl.error = (provider ? provider->displayName() : impl.detector) +
                     " has no voice detector here; using the built-in one";
    }
    impl.segmenter = std::make_unique<PhSpeechSegmenter>(std::move(detector));
  }
  impl.segmenter->setParams(impl.params);

  const PhGraphPort *audio = findInput("audio");
  std::shared_ptr<const PhAudioBuffer> block;
  if (audio && audio->revision() != impl.seenRevision) {
    impl.seenRevision = audio->revision();
    block = audio->value().getAs<PhAudioBuffer>();
    if (block && !block->isValid())
      block.reset();
  }

  if (impl.mode == PhVoiceActivityMode::Hold) {
    const PhGraphPort *listen = findInput("listen");
    const bool held = listen && isTrue(listen->value());
    if (!held && impl.holding) {
      impl.holding = false;
      if (!impl.held.samples.empty())
        impl.finished.push_back(std::move(impl.held));
      impl.held = {};
    } else if (held && !impl.holding) {
      impl.holding = true;
      impl.held = {};
    }
    if (impl.holding && block) {
      if (impl.held.sampleRate != 0 &&
          impl.held.sampleRate != block->sampleRate())
        impl.held = {};
      impl.held.sampleRate = block->sampleRate();
      const auto mono = monoOf(*block);
      impl.held.samples.insert(impl.held.samples.end(), mono.begin(),
                               mono.end());
    }
  } else if (const PhGraphPort *listen = findInput("listen");
             listen && listen->value().isValid() && !isTrue(listen->value())) {
    // Told not to listen -- its own voice is playing -- it hears nothing,
    // and what it was hearing is dropped rather than cut short.
    if (!impl.deaf)
      impl.segmenter->reset();
    impl.deaf = true;
  } else if (block) {
    impl.deaf = false;
    const auto mono = monoOf(*block);
    for (auto &utterance :
         impl.segmenter->push(mono.data(), mono.size(), block->sampleRate()))
      impl.finished.push_back(std::move(utterance));
  }

  const bool speaking = impl.mode == PhVoiceActivityMode::Hold
                            ? impl.holding
                            : impl.segmenter->speaking();
  if (auto *port = findOutput("speaking"))
    port->setValue(PhVariant(speaking));
  if (auto *port = findOutput("probability"))
    port->setValue(PhVariant(double(impl.mode == PhVoiceActivityMode::Hold
                                        ? (impl.holding ? 1.0f : 0.0f)
                                        : impl.segmenter->probability())));
  if (auto *port = findOutput("error"))
    port->setValue(PhVariant(impl.error));
  if (speaking && !impl.wasSpeaking)
    trigger("started");
  impl.wasSpeaking = speaking;

  if (!impl.finished.empty()) {
    auto utterance = std::move(impl.finished.front());
    impl.finished.pop_front();
    if (auto *port = findOutput("utterance"))
      port->setValue(PhVariant(std::make_shared<PhAudioBuffer>(
          std::move(utterance.samples), 1, utterance.sampleRate)));
    trigger("ended");
  }
}

PH_GRAPH_AI_MODEL_DEFINE(PhVoiceActivityNode, _impl->model, _impl->detector)

PH_REGISTRATION {
  PhType<PhVoiceActivityNode> type("VoiceActivityNode");
  type.module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::Description,
                 "Cuts speech out of `audio` an utterance at a time, for "
                 "Speech to Text.")
      .begin_enum<PhVoiceActivityMode>("VoiceActivityMode")
      .value("Voice", PhVoiceActivityMode::Voice)
      .value("Hold", PhVoiceActivityMode::Hold)
      .end_enum()
      .method("detectorChoices", &PhVoiceActivityNode::detectorChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "detector", [](const PhVoiceActivityNode &n) { return n.detector(); },
          [](PhVoiceActivityNode &n, const std::string &v) {
            n.setDetector(v);
          })
      .meta("options_method", "detectorChoices")
      .meta(PhMeta::Description,
            "What tells speech from the rest. Built-in: loudness above the "
            "room, no model. A provider's (Whisper's Silero) is not fooled by "
            "noise, given its model.");
  phRegisterGraphAiModel(type,
                         "The detector's model; Default is the provider's.");
  type.property(
          "mode",
          [](const PhVoiceActivityNode &n) {
            return static_cast<int>(n.mode());
          },
          [](PhVoiceActivityNode &n, int v) {
            n.setMode(static_cast<PhVoiceActivityMode>(v));
          })
      .meta(PhMeta::Enum, "VoiceActivityMode")
      .meta(PhMeta::Description,
            "Voice: the detector decides, while `listen` is not false (wire "
            "an Audio Out's `playing` through a Not so it does not hear its "
            "own voice). Hold: an utterance is what is heard while `listen` is "
            "true (push to talk).")
      .property(
          "threshold",
          [](const PhVoiceActivityNode &n) { return n.threshold(); },
          [](PhVoiceActivityNode &n, float v) { n.setThreshold(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How sure the detector must be that it is speech (0..1).")
      .property(
          "minSpeech",
          [](const PhVoiceActivityNode &n) { return n.minSpeech(); },
          [](PhVoiceActivityNode &n, double v) { n.setMinSpeech(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds of speech below which it was a noise, not an utterance.")
      .property(
          "silence", [](const PhVoiceActivityNode &n) { return n.silence(); },
          [](PhVoiceActivityNode &n, double v) { n.setSilence(v); })
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Description,
            "Seconds of quiet that end an utterance. Longer keeps a pause "
            "between sentences in one; shorter answers sooner.")
      .property(
          "preRoll", [](const PhVoiceActivityNode &n) { return n.preRoll(); },
          [](PhVoiceActivityNode &n, double v) { n.setPreRoll(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Seconds kept from before speech was heard, so the first syllable "
            "is not cut off.")
      .property(
          "maxSeconds",
          [](const PhVoiceActivityNode &n) { return n.maxSeconds(); },
          [](PhVoiceActivityNode &n, double v) { n.setMaxSeconds(v); })
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "An utterance is cut at this length and the rest goes on as the "
            "next.");
}
