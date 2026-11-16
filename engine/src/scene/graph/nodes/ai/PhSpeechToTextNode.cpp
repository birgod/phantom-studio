#include "scene/graph/nodes/ai/PhSpeechToTextNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/ai/PhTranscriberNode.hpp"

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
};

PhSpeechToTextNode::PhSpeechToTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Speech to Text");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("transcriber", "transcriber");
  addInput("audio", "audio");
  addOutput("text", "string");
  addOutput("busy", "bool");
  addOutput("error", "string");
  addExecOutput("heard");
  addExecOutput("failed");
}

PhSpeechToTextNode::~PhSpeechToTextNode() = default;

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
          "Activity node's utterance, an Audio Clip) with the transcriber "
          "wired into `transcriber`.");
}
