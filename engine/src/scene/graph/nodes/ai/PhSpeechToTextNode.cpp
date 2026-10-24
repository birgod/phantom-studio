#include "PhSpeechToTextNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAudioBuffer.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiChoices.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include <deque>

namespace {
// Shorter than this is a click, or a microphone's block wired straight in.
constexpr double kShortestRecording = 0.2;

struct Recording {
  std::vector<float> samples; // mono
  int sampleRate = 0;
};
} // namespace

struct PhSpeechToTextNode::Impl {
  std::string provider;
  std::string model;
  std::string language;
  std::string hints;

  uint64_t seenRevision = 0;
  std::deque<Recording> waiting;
  bool tooShort = false; // what arrived is not something to transcribe

  // The recording being transcribed (graph thread -> worker).
  PhAiTranscriptionRequest job;
  std::string jobProvider;

  std::string resultText;
  std::string resultError;

  std::string text;
  std::string error;
  uint64_t heardPulse = 0;
  uint64_t failedPulse = 0;
};

PhSpeechToTextNode::PhSpeechToTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Speech to Text");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addOutput("text", "string");
  addOutput("busy", "bool");
  addOutput("error", "string");
  addExecOutput("heard");
  addExecOutput("failed");
}

PhSpeechToTextNode::~PhSpeechToTextNode() = default;

const std::string &PhSpeechToTextNode::provider() const {
  return _impl->provider;
}
void PhSpeechToTextNode::setProvider(const std::string &value) {
  if (_impl->provider == value)
    return;
  _impl->provider = value;
  notifyPropertyChanged("provider");
}

const std::string &PhSpeechToTextNode::model() const { return _impl->model; }
void PhSpeechToTextNode::setModel(const std::string &value) {
  if (_impl->model == value)
    return;
  _impl->model = value;
  notifyPropertyChanged("model");
}

const std::string &PhSpeechToTextNode::language() const {
  return _impl->language;
}
void PhSpeechToTextNode::setLanguage(const std::string &value) {
  if (_impl->language == value)
    return;
  _impl->language = value;
  notifyPropertyChanged("language");
}

const std::string &PhSpeechToTextNode::hints() const { return _impl->hints; }
void PhSpeechToTextNode::setHints(const std::string &value) {
  if (_impl->hints == value)
    return;
  _impl->hints = value;
  notifyPropertyChanged("hints");
}

std::string PhSpeechToTextNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Transcription);
}

std::string PhSpeechToTextNode::modelChoices() const {
  return phAiTranscriptionModelChoices(_impl->provider, _impl->model);
}

bool PhSpeechToTextNode::needsGraphTick() const {
  return PhAsyncGraphNode::needsGraphTick() || !_impl->waiting.empty();
}

void PhSpeechToTextNode::onAsyncReset() {
  _impl->waiting.clear();
  _impl->tooShort = false;
  _impl->text.clear();
  _impl->error.clear();
}

void PhSpeechToTextNode::onProcessTick() {
  auto &impl = *_impl;
  if (const PhGraphPort *audio = findInput("audio");
      audio && audio->revision() != impl.seenRevision) {
    impl.seenRevision = audio->revision();
    if (auto block = audio->value().getAs<PhAudioBuffer>();
        block && block->isValid() && block->sampleRate() > 0) {
      const int channels = block->channels();
      const auto &samples = block->samples();
      Recording recording;
      recording.sampleRate = block->sampleRate();
      recording.samples.resize(samples.size() / channels);
      for (size_t f = 0; f < recording.samples.size(); ++f) {
        float mixed = 0;
        for (int c = 0; c < channels; ++c)
          mixed += samples[f * channels + c];
        recording.samples[f] = mixed / channels;
      }
      impl.tooShort =
          recording.samples.size() < kShortestRecording * recording.sampleRate;
      if (!impl.tooShort)
        impl.waiting.push_back(std::move(recording));
    }
  }

  if (auto *port = findOutput("text"))
    port->setValue(PhVariant(impl.text));
  if (auto *port = findOutput("busy"))
    port->setValue(PhVariant(isRunning() || !impl.waiting.empty()));
  if (auto *port = findOutput("error"))
    port->setValue(PhVariant(
        impl.tooShort && impl.error.empty()
            ? std::string("audio arrives a few milliseconds at a time: put a "
                          "Voice Activity node in front to cut utterances")
            : impl.error));
  if (auto *port = findOutput("heard"); port && impl.heardPulse > 0)
    port->setValue(impl.heardPulse);
  if (auto *port = findOutput("failed"); port && impl.failedPulse > 0)
    port->setValue(impl.failedPulse);
}

bool PhSpeechToTextNode::prepareJob() {
  if (_impl->waiting.empty())
    return false;
  Recording recording = std::move(_impl->waiting.front());
  _impl->waiting.pop_front();
  _impl->job = {};
  _impl->job.model = _impl->model;
  _impl->job.samples = std::move(recording.samples);
  _impl->job.sampleRate = recording.sampleRate;
  _impl->job.language = _impl->language;
  _impl->job.prompt = _impl->hints;
  _impl->jobProvider = _impl->provider;
  return true;
}

void PhSpeechToTextNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  PhAiProvider *provider =
      server
          ? server->resolveProvider(_impl->jobProvider, PhAiNeed::Transcription)
          : nullptr;
  if (!provider) {
    _impl->resultError = _impl->jobProvider.empty()
                             ? "no provider that transcribes speech"
                             : "AI provider not found: " + _impl->jobProvider;
    return;
  }
  if (!provider->can(PhAiNeed::Transcription)) {
    _impl->resultError = provider->displayName() + " cannot transcribe speech";
    return;
  }
  const PhAiResponse response = provider->transcribe(_impl->job);
  if (response.ok)
    _impl->resultText = response.message.content;
  else
    _impl->resultError = response.errorMessage.empty() ? "transcription failed"
                                                       : response.errorMessage;
}

void PhSpeechToTextNode::publishResult() {
  _impl->error = _impl->resultError;
  if (!_impl->error.empty()) {
    ++_impl->failedPulse;
    return;
  }
  // Silence the service heard as nothing is not something said.
  if (_impl->resultText.find_first_not_of(" \t\r\n") == std::string::npos)
    return;
  _impl->text = _impl->resultText;
  ++_impl->heardPulse;
}

PH_REGISTRATION {
  PhType<PhSpeechToTextNode>("SpeechToTextNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(
          PhMeta::Description,
          "Writes out what is said in each recording on `audio` (a Voice "
          "Activity node's utterance, an Audio Clip).")
      .method("providerChoices", &PhSpeechToTextNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelChoices", &PhSpeechToTextNode::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .property(
          "provider", [](const PhSpeechToTextNode &n) { return n.provider(); },
          [](PhSpeechToTextNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices")
      .property(
          "model", [](const PhSpeechToTextNode &n) { return n.model(); },
          [](PhSpeechToTextNode &n, const std::string &v) { n.setModel(v); })
      .meta("options_method", "modelChoices")
      .property(
          "language", [](const PhSpeechToTextNode &n) { return n.language(); },
          [](PhSpeechToTextNode &n, const std::string &v) { n.setLanguage(v); })
      .meta(PhMeta::Description,
            "The spoken language as ISO-639-1 (\"ja\", \"en\"); empty lets "
            "the model tell.")
      .property(
          "hints", [](const PhSpeechToTextNode &n) { return n.hints(); },
          [](PhSpeechToTextNode &n, const std::string &v) { n.setHints(v); })
      .meta(PhMeta::Description,
            "Words to expect -- names, jargon -- so they are spelled right.");
}
