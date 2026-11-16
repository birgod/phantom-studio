#include "scene/graph/nodes/ai/PhTextToSpeechNode.hpp"

#include "ai/PhSpeechText.hpp"
#include "audio/PhAudioBuffer.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ai/PhVoiceNode.hpp"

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

} // namespace

struct PhTextToSpeechNode::Impl {
  PhSpeechWhenBusy whenBusy = PhSpeechWhenBusy::Queue;

  uint64_t seenText = 0;
  uint64_t seenSpeak = 0;
  uint64_t seenStop = 0;
  bool pulsed = false; // `speak` has been used: text alone no longer speaks
  std::deque<std::string> waiting;

  // What is being said, and in what voice (graph thread -> worker).
  std::shared_ptr<PhSpeechSynthesizer> voice;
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
  addInput("voice", "voice");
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

PhSpeechWhenBusy PhTextToSpeechNode::whenBusy() const {
  return _impl->whenBusy;
}
PH_TTS_SETTER(PhSpeechWhenBusy, whenBusy, setWhenBusy)

#undef PH_TTS_SETTER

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
  const PhVoiceNode *node = phWiredVoice(*this);
  std::shared_ptr<PhSpeechSynthesizer> voice =
      node ? node->synthesizer() : nullptr;
  if (!voice)
    return;
  if (_impl->warming.valid())
    _impl->warming.wait();
  // Behind the scenes as the speaking is (PhAsyncGraphNode): a library's
  // threads started here take this one's priority.
  _impl->warming = std::async(std::launch::async, [voice = std::move(voice)] {
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    voice->prepare();
    PhThread::setCurrentThreadPriority(PhThread::Priority::Normal);
  });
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
    // The voice as it is now: changes to it are heard from the next text.
    const PhVoiceNode *node = phWiredVoice(*this);
    impl.voice = node ? node->synthesizer() : nullptr;
    impl.jobSentences = std::move(sentences);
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
  if (!impl.voice) {
    impl.resultError = "no voice: wire a voice node (VOICEVOX, OpenAI, "
                       "Gemini) into `voice`";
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
    const PhAiResponse response = impl.voice->synthesize(sentence, onAudio);
    if (!response.ok && !cancelled()) {
      impl.resultError = response.errorMessage.empty()
                             ? "speech synthesis failed"
                             : response.errorMessage;
      break;
    }
  }
  impl.resultCancelled = cancelled();
  impl.voice.reset(); // let go of the service between texts
}

void PhTextToSpeechNode::publishResult() {
  auto &impl = *_impl;
  if (impl.resultCancelled)
    return; // `stopped` said so
  impl.error = impl.resultError;
  impl.finish = impl.error.empty() ? "done" : "failed";
}

PH_REGISTRATION {
  PhType<PhTextToSpeechNode>("TextToSpeechNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "Says what arrives on `text` in the voice wired into "
                 "`voice`; wire `audio` to an Audio Out to hear it.")
      .begin_enum<PhSpeechWhenBusy>("SpeechWhenBusy")
      .value("Queue", PhSpeechWhenBusy::Queue)
      .value("Interrupt", PhSpeechWhenBusy::Interrupt)
      .end_enum()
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
