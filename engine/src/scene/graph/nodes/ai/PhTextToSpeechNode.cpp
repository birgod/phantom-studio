#include "PhTextToSpeechNode.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAudioBuffer.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhSpeechText.hpp"
#include <atomic>
#include <deque>
#include <future>
#include <mutex>
#include <utility>

namespace {
// Sound made and not yet put out (worker -> graph thread).
struct Piece {
  std::vector<float> samples; // mono
  int sampleRate = 0;
};

PhAiProvider *resolve(const std::string &name) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  return server ? server->resolveProvider(name, PhAiNeed::Speech) : nullptr;
}

PhAiSpeechControls controlsOf(const std::string &name) {
  PhAiProvider *provider = resolve(name);
  return provider && provider->can(PhAiNeed::Speech)
             ? provider->speechControls()
             : PhAiSpeechControls{};
}
} // namespace

struct PhTextToSpeechNode::Impl {
  std::string provider;
  PhGraphAiModel model{PhGraphAiModel::List::Speech, PhAiNeed::Speech};
  std::string voice;
  std::string language;
  std::string instructions;
  float speed = 1.0f;
  float pitch = 0.0f;
  float intonation = 1.0f;
  PhSpeechWhenBusy whenBusy = PhSpeechWhenBusy::Queue;

  uint64_t seenText = 0;
  uint64_t seenSpeak = 0;
  uint64_t seenStop = 0;
  bool pulsed = false; // `speak` has been used: text alone no longer speaks
  std::deque<std::string> waiting;

  // What is being said (graph thread -> worker).
  PhAiSpeechRequest job;
  std::string jobProvider;
  std::vector<std::string> jobSentences;
  bool announce = false; // `started` is still to fire for it

  // Worker -> graph thread, under `mutex`.
  std::mutex mutex;
  std::deque<Piece> pieces;
  bool cancel = false;

  // Worker -> publishResult (the future orders them).
  std::string resultError;
  bool resultCancelled = false;

  std::string error;
  // `done` / `failed` to fire once the step has put out the last of the
  // sound: after `started`, and after `audio`.
  const char *finish = nullptr;
  std::future<void> warming;

  // Cuts what is being made and what waits. True when there was something.
  bool cut(bool running) {
    std::lock_guard lock(mutex);
    const bool something = running || !waiting.empty() || !pieces.empty();
    cancel = running;
    pieces.clear();
    waiting.clear();
    announce = false;
    finish = nullptr;
    return something;
  }
};

PhTextToSpeechNode::PhTextToSpeechNode() : _impl(std::make_unique<Impl>()) {
  setName("Text to Speech");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("text", "string");
  addExecInput("speak");
  addExecInput("stop");
  addOutput("audio", "audio");
  addOutput("busy", "bool");
  addOutput("error", "string");
  addExecOutput("started");
  addExecOutput("done");
  addExecOutput("failed");
  addExecOutput("stopped");
}

PhTextToSpeechNode::~PhTextToSpeechNode() {
  if (_impl->warming.valid())
    _impl->warming.wait();
}

#define PH_TTS_SETTER(TYPE, NAME, SETTER)                                      \
  void PhTextToSpeechNode::SETTER(TYPE value) {                                \
    if (_impl->NAME == value)                                                  \
      return;                                                                  \
    _impl->NAME = value;                                                       \
    notifyPropertyChanged(#NAME);                                              \
  }

const std::string &PhTextToSpeechNode::provider() const {
  return _impl->provider;
}
PH_TTS_SETTER(const std::string &, provider, setProvider)
const std::string &PhTextToSpeechNode::voice() const { return _impl->voice; }
PH_TTS_SETTER(const std::string &, voice, setVoice)
const std::string &PhTextToSpeechNode::language() const {
  return _impl->language;
}
PH_TTS_SETTER(const std::string &, language, setLanguage)
const std::string &PhTextToSpeechNode::instructions() const {
  return _impl->instructions;
}
PH_TTS_SETTER(const std::string &, instructions, setInstructions)
float PhTextToSpeechNode::speed() const { return _impl->speed; }
PH_TTS_SETTER(float, speed, setSpeed)
float PhTextToSpeechNode::pitch() const { return _impl->pitch; }
PH_TTS_SETTER(float, pitch, setPitch)
float PhTextToSpeechNode::intonation() const { return _impl->intonation; }
PH_TTS_SETTER(float, intonation, setIntonation)
PhSpeechWhenBusy PhTextToSpeechNode::whenBusy() const {
  return _impl->whenBusy;
}
PH_TTS_SETTER(PhSpeechWhenBusy, whenBusy, setWhenBusy)

#undef PH_TTS_SETTER

std::string PhTextToSpeechNode::providerChoices() const {
  return phAiProviderChoices(PhAiNeed::Speech);
}

std::string PhTextToSpeechNode::voiceChoices() const {
  return phAiSpeechVoiceChoices(_impl->provider,
                                _impl->model.request(_impl->provider),
                                _impl->voice, phGraphRepublisher(*this));
}

bool PhTextToSpeechNode::hasSpeed() const {
  return controlsOf(_impl->provider).speed;
}
bool PhTextToSpeechNode::hasPitch() const {
  return controlsOf(_impl->provider).pitch;
}
bool PhTextToSpeechNode::hasIntonation() const {
  return controlsOf(_impl->provider).intonation;
}
bool PhTextToSpeechNode::hasInstructions() const {
  return controlsOf(_impl->provider).instructions;
}

bool PhTextToSpeechNode::needsGraphTick() const {
  if (PhAsyncGraphNode::needsGraphTick() || !_impl->waiting.empty() ||
      _impl->finish)
    return true;
  std::lock_guard lock(_impl->mutex);
  return !_impl->pieces.empty();
}

void PhTextToSpeechNode::onAsyncReset() {
  auto &impl = *_impl;
  // What the pins held before the start is not something to say.
  if (const PhGraphPort *text = findInput("text"))
    impl.seenText = text->revision();
  if (const PhGraphPort *speak = findInput("speak"))
    impl.seenSpeak = speak->revision();
  if (const PhGraphPort *stop = findInput("stop"))
    impl.seenStop = stop->revision();
  impl.pulsed = false;
  impl.cut(false);
  impl.error.clear();
}

void PhTextToSpeechNode::onStart() {
  PhAsyncGraphNode::onStart();
  // The first thing said should not wait for the voice to load.
  PhAiProvider *provider = resolve(_impl->provider);
  if (!provider || !provider->can(PhAiNeed::Speech))
    return;
  if (_impl->warming.valid())
    _impl->warming.wait();
  _impl->warming = std::async(
      std::launch::async,
      [provider, model = _impl->model.request(_impl->provider),
       voice = _impl->voice] { provider->prepareSpeech(model, voice); });
}

void PhTextToSpeechNode::onStop() {
  _impl->cut(isRunning());
  PhAsyncGraphNode::onStop();
  if (_impl->warming.valid())
    _impl->warming.wait();
}

void PhTextToSpeechNode::onProcessTick() {
  auto &impl = *_impl;

  if (const PhGraphPort *stop = findInput("stop");
      stop && stop->revision() != impl.seenStop) {
    impl.seenStop = stop->revision();
    if (stop->value().isValid() && impl.cut(isRunning()))
      trigger("stopped");
  }

  const PhGraphPort *text = findInput("text");
  bool say = false;
  if (const PhGraphPort *speak = findInput("speak");
      speak && speak->revision() != impl.seenSpeak) {
    impl.seenSpeak = speak->revision();
    if (speak->value().isValid()) {
      impl.pulsed = true;
      say = true;
    }
  }
  if (text && text->revision() != impl.seenText) {
    impl.seenText = text->revision();
    say = say || !impl.pulsed;
  }
  if (say && text) {
    const std::string words = text->value().toString();
    if (words.find_first_not_of(" \t\r\n") != std::string::npos) {
      if (impl.whenBusy == PhSpeechWhenBusy::Interrupt && impl.cut(isRunning()))
        trigger("stopped");
      impl.waiting.push_back(words);
    }
  }

  // What was made since the last step goes out as one buffer.
  std::vector<float> samples;
  int sampleRate = 0;
  {
    std::lock_guard lock(impl.mutex);
    while (!impl.pieces.empty()) {
      Piece &piece = impl.pieces.front();
      // A change of rate goes out on the next step.
      if (sampleRate != 0 && piece.sampleRate != sampleRate)
        break;
      sampleRate = piece.sampleRate;
      samples.insert(samples.end(), piece.samples.begin(), piece.samples.end());
      impl.pieces.pop_front();
    }
  }
  if (!samples.empty()) {
    if (auto *port = findOutput("audio"))
      port->setValue(PhVariant(
          std::make_shared<PhAudioBuffer>(std::move(samples), 1, sampleRate)));
    if (impl.announce) {
      impl.announce = false;
      trigger("started");
    }
  }

  if (impl.finish) {
    bool drained = false;
    {
      std::lock_guard lock(impl.mutex);
      drained = impl.pieces.empty();
    }
    if (drained) {
      impl.announce = false;
      trigger(std::exchange(impl.finish, nullptr));
    }
  }

  if (auto *port = findOutput("busy"))
    port->setValue(PhVariant(isRunning() || !impl.waiting.empty() ||
                             impl.finish != nullptr));
  if (auto *port = findOutput("error"))
    port->setValue(PhVariant(impl.error));
}

bool PhTextToSpeechNode::prepareJob() {
  auto &impl = *_impl;
  while (!impl.waiting.empty()) {
    std::vector<std::string> sentences = phSplitSpeech(impl.waiting.front());
    impl.waiting.pop_front();
    if (sentences.empty())
      continue;
    impl.job = {};
    impl.job.model = impl.model.request(impl.provider);
    impl.job.voice = impl.voice;
    impl.job.language = impl.language;
    impl.job.instructions = impl.instructions;
    impl.job.speed = impl.speed;
    impl.job.pitch = impl.pitch;
    impl.job.intonation = impl.intonation;
    impl.jobSentences = std::move(sentences);
    impl.jobProvider = impl.provider;
    impl.announce = true;
    std::lock_guard lock(impl.mutex);
    impl.cancel = false;
    return true;
  }
  return false;
}

void PhTextToSpeechNode::runJob() {
  auto &impl = *_impl;
  impl.resultError.clear();
  impl.resultCancelled = false;
  PhAiProvider *provider = resolve(impl.jobProvider);
  if (!provider) {
    impl.resultError = impl.jobProvider.empty()
                           ? "no provider that speaks"
                           : "AI provider not found: " + impl.jobProvider;
    return;
  }
  if (!provider->can(PhAiNeed::Speech)) {
    impl.resultError = provider->displayName() + " cannot speak";
    return;
  }
  const auto onAudio = [&impl](std::span<const float> samples, int sampleRate) {
    std::lock_guard lock(impl.mutex);
    if (impl.cancel)
      return false;
    if (!samples.empty() && sampleRate > 0)
      impl.pieces.push_back(
          {std::vector<float>(samples.begin(), samples.end()), sampleRate});
    return true;
  };
  const auto cancelled = [&impl] {
    std::lock_guard lock(impl.mutex);
    return impl.cancel;
  };
  for (const auto &sentence : impl.jobSentences) {
    if (cancelled())
      break;
    PhAiSpeechRequest request = impl.job;
    request.text = sentence;
    const PhAiResponse response = provider->synthesize(request, onAudio);
    if (!response.ok && !cancelled()) {
      impl.resultError = response.errorMessage.empty()
                             ? "speech synthesis failed"
                             : response.errorMessage;
      break;
    }
  }
  impl.resultCancelled = cancelled();
}

void PhTextToSpeechNode::publishResult() {
  auto &impl = *_impl;
  if (impl.resultCancelled)
    return; // `stopped` said so
  impl.error = impl.resultError;
  impl.finish = impl.error.empty() ? "done" : "failed";
}

PH_GRAPH_AI_MODEL_DEFINE(PhTextToSpeechNode, _impl->model, _impl->provider)

PH_REGISTRATION {
  PhType<PhTextToSpeechNode> type("TextToSpeechNode");
  type.module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Says what arrives on `text` in a provider's voice; wire "
                 "`audio` to an Audio Out to hear it.")
      .begin_enum<PhSpeechWhenBusy>("SpeechWhenBusy")
      .value("Queue", PhSpeechWhenBusy::Queue)
      .value("Interrupt", PhSpeechWhenBusy::Interrupt)
      .end_enum()
      .method("providerChoices", &PhTextToSpeechNode::providerChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("voiceChoices", &PhTextToSpeechNode::voiceChoices)
      .meta(PhMeta::ReadOnly, true)
      .readonly_property("hasSpeed", &PhTextToSpeechNode::hasSpeed)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("hasPitch", &PhTextToSpeechNode::hasPitch)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("hasIntonation", &PhTextToSpeechNode::hasIntonation)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("hasInstructions",
                         &PhTextToSpeechNode::hasInstructions)
      .meta(PhMeta::EditorVisible, false)
      .property(
          "provider", [](const PhTextToSpeechNode &n) { return n.provider(); },
          [](PhTextToSpeechNode &n, const std::string &v) { n.setProvider(v); })
      .meta("options_method", "providerChoices");
  phRegisterGraphAiModel(type,
                         "The model that speaks; Default is the provider's.");
  type.property(
          "voice", [](const PhTextToSpeechNode &n) { return n.voice(); },
          [](PhTextToSpeechNode &n, const std::string &v) { n.setVoice(v); })
      .meta("options_method", "voiceChoices")
      .meta(PhMeta::Description,
            "Who speaks: one of the provider's voices (a VOICEVOX character's "
            "style). Default is its first.")
      .property(
          "language", [](const PhTextToSpeechNode &n) { return n.language(); },
          [](PhTextToSpeechNode &n, const std::string &v) { n.setLanguage(v); })
      .meta(PhMeta::Description,
            "The language as ISO-639-1 (\"ja\", \"en\"); empty is the "
            "voice's.")
      .property(
          "instructions",
          [](const PhTextToSpeechNode &n) { return n.instructions(); },
          [](PhTextToSpeechNode &n, const std::string &v) {
            n.setInstructions(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "hasInstructions")
      .meta(PhMeta::Description,
            "How to say it, in words: \"cheerfully\", \"whispering\".")
      .property(
          "speed", [](const PhTextToSpeechNode &n) { return n.speed(); },
          [](PhTextToSpeechNode &n, float v) { n.setSpeed(v); })
      .meta(PhMeta::EditorVisibleWhen, "hasSpeed")
      .meta(PhMeta::Min, 0.25)
      .meta(PhMeta::Max, 4.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "1 is as fast as the voice speaks.")
      .property(
          "pitch", [](const PhTextToSpeechNode &n) { return n.pitch(); },
          [](PhTextToSpeechNode &n, float v) { n.setPitch(v); })
      .meta(PhMeta::EditorVisibleWhen, "hasPitch")
      .meta(PhMeta::Min, -12.0)
      .meta(PhMeta::Max, 12.0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Description, "Semitones up or down from the voice's.")
      .property(
          "intonation",
          [](const PhTextToSpeechNode &n) { return n.intonation(); },
          [](PhTextToSpeechNode &n, float v) { n.setIntonation(v); })
      .meta(PhMeta::EditorVisibleWhen, "hasIntonation")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much the pitch moves: 0 is flat, 1 as the voice has it.")
      .property(
          "whenBusy",
          [](const PhTextToSpeechNode &n) {
            return static_cast<int>(n.whenBusy());
          },
          [](PhTextToSpeechNode &n, int v) {
            n.setWhenBusy(static_cast<PhSpeechWhenBusy>(v));
          })
      .meta(PhMeta::Enum, "SpeechWhenBusy")
      .meta(PhMeta::Description,
            "Queue: what arrives while speaking is said next. Interrupt: it "
            "cuts what is being said.");
}
