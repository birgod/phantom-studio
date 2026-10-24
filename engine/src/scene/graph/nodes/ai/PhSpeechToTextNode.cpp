#include "PhSpeechToTextNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAudioBuffer.hpp"
#include "PhEngine.hpp"
#include "PhGraphAiChoices.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>
#include <deque>

namespace {
// Shorter than this is a click, not a phrase.
constexpr double kShortestPhrase = 0.3;

struct Phrase {
  std::vector<float> samples; // mono
  int sampleRate = 0;
};
} // namespace

struct PhSpeechToTextNode::Impl {
  std::string provider;
  std::string model;
  std::string language;
  std::string hints;
  PhSpeechToTextMode mode = PhSpeechToTextMode::Voice;
  float threshold = 0.02f;
  double silence = 0.8;
  double maxSeconds = 30;

  // Recording (graph thread).
  uint64_t seenRevision = 0;
  bool recording = false;
  Phrase current;
  double quiet = 0; // seconds below the threshold
  std::deque<Phrase> finished;

  // The phrase being transcribed (graph thread -> worker).
  PhAiTranscriptionRequest job;
  std::string jobProvider;

  std::string resultText;
  std::string resultError;

  std::string text;
  std::string error;
  uint64_t heardPulse = 0;
  uint64_t failedPulse = 0;

  void finish() {
    if (current.sampleRate > 0 &&
        current.samples.size() >= kShortestPhrase * current.sampleRate)
      finished.push_back(std::move(current));
    current = {};
    recording = false;
    quiet = 0;
  }
};

PhSpeechToTextNode::PhSpeechToTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Speech to Text");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addInput("listen", "bool");
  addOutput("text", "string");
  addOutput("listening", "bool");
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

PhSpeechToTextMode PhSpeechToTextNode::mode() const { return _impl->mode; }
void PhSpeechToTextNode::setMode(PhSpeechToTextMode value) {
  if (_impl->mode == value)
    return;
  _impl->mode = value;
  notifyPropertyChanged("mode");
}

float PhSpeechToTextNode::threshold() const { return _impl->threshold; }
void PhSpeechToTextNode::setThreshold(float value) {
  if (_impl->threshold == value)
    return;
  _impl->threshold = value;
  notifyPropertyChanged("threshold");
}

double PhSpeechToTextNode::silence() const { return _impl->silence; }
void PhSpeechToTextNode::setSilence(double value) {
  if (_impl->silence == value)
    return;
  _impl->silence = value;
  notifyPropertyChanged("silence");
}

double PhSpeechToTextNode::maxSeconds() const { return _impl->maxSeconds; }
void PhSpeechToTextNode::setMaxSeconds(double value) {
  if (_impl->maxSeconds == value)
    return;
  _impl->maxSeconds = value;
  notifyPropertyChanged("maxSeconds");
}

std::string PhSpeechToTextNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Transcription);
}

std::string PhSpeechToTextNode::modelChoices() const {
  return phAiTranscriptionModelChoices(_impl->provider, _impl->model);
}

bool PhSpeechToTextNode::needsGraphTick() const {
  return PhAsyncGraphNode::needsGraphTick() || !_impl->finished.empty();
}

void PhSpeechToTextNode::onAsyncReset() {
  _impl->recording = false;
  _impl->current = {};
  _impl->finished.clear();
  _impl->quiet = 0;
  _impl->text.clear();
  _impl->error.clear();
}

void PhSpeechToTextNode::onProcessTick() {
  auto &impl = *_impl;
  const PhGraphPort *audio = findInput("audio");
  const PhGraphPort *listen = findInput("listen");
  const bool held = listen && listen->value().isValid() &&
                    listen->value().toString() != "false" &&
                    listen->value().toString() != "0";

  std::shared_ptr<const PhAudioBuffer> block;
  if (audio && audio->revision() != impl.seenRevision) {
    impl.seenRevision = audio->revision();
    block = audio->value().getAs<PhAudioBuffer>();
  }

  if (impl.mode == PhSpeechToTextMode::Clip) {
    if (block && block->isValid()) {
      impl.current = {};
      impl.current.sampleRate = block->sampleRate();
      const int channels = block->channels();
      const auto &samples = block->samples();
      impl.current.samples.resize(samples.size() / channels);
      for (size_t f = 0; f < impl.current.samples.size(); ++f) {
        float mixed = 0;
        for (int c = 0; c < channels; ++c)
          mixed += samples[f * channels + c];
        impl.current.samples[f] = mixed / channels;
      }
      impl.finish();
    }
    block.reset(); // the whole of it is already one recording
  } else if (impl.mode == PhSpeechToTextMode::Hold) {
    if (held && !impl.recording)
      impl.recording = true;
    else if (!held && impl.recording)
      impl.finish();
  }

  if (block && block->isValid()) {
    const int channels = block->channels();
    const auto &samples = block->samples();
    const size_t frames = samples.size() / channels;
    double sum = 0;
    std::vector<float> mono(frames);
    for (size_t f = 0; f < frames; ++f) {
      float mixed = 0;
      for (int c = 0; c < channels; ++c)
        mixed += samples[f * channels + c];
      mono[f] = mixed / channels;
      sum += double(mono[f]) * mono[f];
    }
    const double level = frames > 0 ? std::sqrt(sum / frames) : 0.0;
    const double seconds =
        block->sampleRate() > 0 ? double(frames) / block->sampleRate() : 0.0;

    if (impl.mode == PhSpeechToTextMode::Voice && !impl.recording &&
        level > impl.threshold)
      impl.recording = true;
    if (impl.recording) {
      if (impl.current.sampleRate != 0 &&
          impl.current.sampleRate != block->sampleRate())
        impl.finish(); // a new device: what was recorded is one phrase
      impl.recording = true;
      impl.current.sampleRate = block->sampleRate();
      impl.current.samples.insert(impl.current.samples.end(), mono.begin(),
                                  mono.end());
      if (impl.mode == PhSpeechToTextMode::Voice) {
        impl.quiet = level > impl.threshold ? 0 : impl.quiet + seconds;
        if (impl.quiet >= impl.silence)
          impl.finish();
      }
      if (impl.recording &&
          impl.current.samples.size() >=
              impl.maxSeconds * std::max(1, impl.current.sampleRate))
        impl.finish();
    }
  }

  if (auto *port = findOutput("text"))
    port->setValue(PhVariant(impl.text));
  if (auto *port = findOutput("listening"))
    port->setValue(PhVariant(impl.recording));
  if (auto *port = findOutput("error"))
    port->setValue(PhVariant(impl.error));
  if (auto *port = findOutput("heard"); port && impl.heardPulse > 0)
    port->setValue(impl.heardPulse);
  if (auto *port = findOutput("failed"); port && impl.failedPulse > 0)
    port->setValue(impl.failedPulse);
}

bool PhSpeechToTextNode::prepareJob() {
  if (_impl->finished.empty())
    return false;
  Phrase phrase = std::move(_impl->finished.front());
  _impl->finished.pop_front();
  _impl->job = {};
  _impl->job.model = _impl->model;
  _impl->job.samples = std::move(phrase.samples);
  _impl->job.sampleRate = phrase.sampleRate;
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
  // Silence the service heard as nothing is not a phrase.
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
      .type_meta(PhMeta::Description,
                 "Writes out what is said in `audio`, a phrase at a time.")
      .begin_enum<PhSpeechToTextMode>("SpeechToTextMode")
      .value("Hold", PhSpeechToTextMode::Hold)
      .value("Voice", PhSpeechToTextMode::Voice)
      .value("Clip", PhSpeechToTextMode::Clip)
      .end_enum()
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
            "Words to expect -- names, jargon -- so they are spelled right.")
      .property(
          "mode",
          [](const PhSpeechToTextNode &n) {
            return static_cast<int>(n.mode());
          },
          [](PhSpeechToTextNode &n, int v) {
            n.setMode(static_cast<PhSpeechToTextMode>(v));
          })
      .meta(PhMeta::Enum, "SpeechToTextMode")
      .meta(PhMeta::Description,
            "Hold: records while `listen` is true. Voice: starts when the "
            "level passes `threshold`, ends after `silence` of quiet. Clip: "
            "each recording that arrives whole (an Audio Clip node) is one.")
      .property(
          "threshold",
          [](const PhSpeechToTextNode &n) { return n.threshold(); },
          [](PhSpeechToTextNode &n, float v) { n.setThreshold(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.005)
      .property(
          "silence", [](const PhSpeechToTextNode &n) { return n.silence(); },
          [](PhSpeechToTextNode &n, double v) { n.setSilence(v); })
      .meta(PhMeta::Min, 0.1)
      .property(
          "maxSeconds",
          [](const PhSpeechToTextNode &n) { return n.maxSeconds(); },
          [](PhSpeechToTextNode &n, double v) { n.setMaxSeconds(v); })
      .meta(PhMeta::Min, 1.0);
}
