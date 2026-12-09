#include "scene/graph/nodes/ai/PhSpeechToTextNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ai/PhTranscriberNode.hpp"

#include <algorithm>
#include <chrono>
#include <deque>

namespace {
using Clock = std::chrono::steady_clock;

// Shorter than this is a click, or a microphone's block wired straight in.
constexpr double kShortestRecording = 0.2;

// What may stand before a wake word that begins a line, and after it: spaces
// and punctuation, ASCII and Japanese ("ロボ、立って", "Robo, sit").
constexpr std::string_view kPauses[] = {
    " ",      "\t",     "\r",     "\n",     ",",      ".",      "!",
    "?",      ":",      ";",      "\u3001", "\u3002", "\uff0c", "\uff0e",
    "\uff01", "\uff1f", "\u3000", "\u2026", "\u300c", "\u300d"};

size_t skipPauses(std::string_view text, size_t at) {
  for (bool skipped = true; skipped && at < text.size();) {
    skipped = false;
    for (std::string_view pause : kPauses)
      if (text.substr(at).starts_with(pause)) {
        at += pause.size();
        skipped = true;
        break;
      }
  }
  return at;
}

std::string lowerAscii(std::string_view text) {
  std::string lower(text);
  for (char &c : lower)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return lower;
}

struct Recording {
  std::vector<float> samples; // mono
  int sampleRate = 0;
  // When it began to be said: what a wake word's window is judged by, not
  // when the transcription came, seconds later.
  Clock::time_point began;
};
} // namespace

struct PhSpeechToTextNode::Impl {
  uint64_t seenRevision = 0;
  std::deque<Recording> waiting;
  bool tooShort = false; // what arrived is not something to transcribe

  // The recording being transcribed, and by what (graph thread -> worker).
  Recording job;
  std::shared_ptr<PhTranscriber> transcriber;

  std::string resultText;
  std::string resultError;

  std::string text;
  std::string error;
  uint64_t heardPulse = 0;
  uint64_t failedPulse = 0;

  std::string wakeWords;
  double awakeFor = 10.0;
  Clock::time_point awakeUntil{};
  std::string overheard;
  uint64_t wokePulse = 0;
  uint64_t ignoredPulse = 0;

  void keepAwake(Clock::time_point now) {
    awakeUntil = now + std::chrono::duration_cast<Clock::duration>(
                           std::chrono::duration<double>(awakeFor));
  }
};

PhWakeWordMatch phFindWakeWord(std::string_view line, std::string_view words) {
  const std::string text = lowerAscii(line);
  size_t best = std::string::npos, length = 0;
  while (!words.empty()) {
    const size_t comma = words.find(',');
    std::string_view word = words.substr(0, comma);
    words = comma == std::string_view::npos ? std::string_view()
                                            : words.substr(comma + 1);
    const size_t first = word.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
      continue;
    word = word.substr(first, word.find_last_not_of(" \t\r\n") - first + 1);
    const size_t at = text.find(lowerAscii(word));
    if (at < best) {
      best = at;
      length = word.size();
    }
  }
  PhWakeWordMatch match;
  if (best == std::string::npos)
    return match;
  match.found = true;
  match.rest = skipPauses(text, 0) == best
                   ? std::string(line.substr(skipPauses(line, best + length)))
                   : std::string(line);
  return match;
}

PhSpeechToTextNode::PhSpeechToTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Speech to Text");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("transcriber", "transcriber");
  addInput("audio", "audio");
  addInput("awake", "bool");
  addOutput("text", "string");
  addOutput("busy", "bool");
  addOutput("error", "string");
  addOutput("overheard", "string");
  addExecOutput("heard");
  addExecOutput("failed");
  addExecOutput("woke");
  addExecOutput("ignored");
}

PhSpeechToTextNode::~PhSpeechToTextNode() = default;

const std::string &PhSpeechToTextNode::wakeWords() const {
  return _impl->wakeWords;
}

void PhSpeechToTextNode::setWakeWords(const std::string &words) {
  _impl->wakeWords = words;
}

double PhSpeechToTextNode::awakeFor() const { return _impl->awakeFor; }

void PhSpeechToTextNode::setAwakeFor(double seconds) {
  _impl->awakeFor = std::max(0.0, seconds);
}

bool PhSpeechToTextNode::needsGraphTick() const {
  return PhAsyncGraphNode::needsGraphTick() || !_impl->waiting.empty();
}

void PhSpeechToTextNode::onAsyncReset() {
  _impl->waiting.clear();
  _impl->tooShort = false;
  _impl->text.clear();
  _impl->error.clear();
  _impl->overheard.clear();
  _impl->awakeUntil = {};
}

void PhSpeechToTextNode::onProcessTick() {
  auto &impl = *_impl;
  if (const PhGraphPort *awake = findInput("awake");
      awake && awake->value().isValid() && awake->value().toBool())
    impl.keepAwake(Clock::now());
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
      recording.began =
          Clock::now() - std::chrono::duration_cast<Clock::duration>(
                             std::chrono::duration<double>(
                                 static_cast<double>(recording.samples.size()) /
                                 recording.sampleRate));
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
  if (auto *port = findOutput("overheard"))
    port->setValue(PhVariant(impl.overheard));
  if (auto *port = findOutput("woke"); port && impl.wokePulse > 0)
    port->setValue(impl.wokePulse);
  if (auto *port = findOutput("ignored"); port && impl.ignoredPulse > 0)
    port->setValue(impl.ignoredPulse);
}

bool PhSpeechToTextNode::prepareJob() {
  if (_impl->waiting.empty())
    return false;
  _impl->job = std::move(_impl->waiting.front());
  _impl->waiting.pop_front();
  const PhTranscriberNode *node = phWiredTranscriber(*this);
  _impl->transcriber = node ? node->transcriber() : nullptr;
  return true;
}

void PhSpeechToTextNode::runJob() {
  _impl->resultText.clear();
  _impl->resultError.clear();
  auto transcriber = std::move(_impl->transcriber);
  if (!transcriber) {
    _impl->resultError = "no transcriber: wire a transcriber node (Whisper, "
                         "OpenAI, Gemini) into `transcriber`";
    return;
  }
  const PhAiResponse response =
      transcriber->transcribe(_impl->job.samples, _impl->job.sampleRate);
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
  auto &impl = *_impl;
  std::string line = impl.resultText;
  if (!impl.wakeWords.empty()) {
    const Clock::time_point now = Clock::now();
    const PhWakeWordMatch match = phFindWakeWord(line, impl.wakeWords);
    if (match.found) {
      ++impl.wokePulse;
      line = match.rest;
    } else if (impl.job.began > impl.awakeUntil) {
      impl.overheard = line; // someone else's
      ++impl.ignoredPulse;
      return;
    }
    impl.keepAwake(now); // the conversation goes on
    if (skipPauses(line, 0) == line.size())
      return; // the name alone: listening now
  }
  impl.text = std::move(line);
  ++impl.heardPulse;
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
          "Activity node's utterance, an Audio Clip) with the transcriber "
          "wired into `transcriber`.")
      .property("wakeWords", &PhSpeechToTextNode::wakeWords,
                &PhSpeechToTextNode::setWakeWords)
      .meta(PhMeta::Description,
            "Names it answers to, separated by commas (letters in either "
            "case). Set, a line is heard only when it holds one, within "
            "`awakeFor` seconds of the last line heard, or while `awake` is "
            "true; a name that begins the line is taken off it. Empty: "
            "every line is heard.")
      .property("awakeFor", &PhSpeechToTextNode::awakeFor,
                &PhSpeechToTextNode::setAwakeFor)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "With wake words: seconds after a line heard, or after `awake` "
            "was last true, in which a line without one is heard too.");
}
