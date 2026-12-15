#include "scene/graph/nodes/audio/PhVoiceActivityNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "audio/PhSpeechSegmenter.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/audio/PhVoiceDetectorNode.hpp"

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
  PhVoiceActivityMode mode = PhVoiceActivityMode::Voice;
  PhSpeechSegmenterParams params;

  // Made of the wired detector, as it was then: which node, and its version.
  std::unique_ptr<PhSpeechSegmenter> segmenter;
  bool built = false;
  std::string builtFrom;
  uint64_t builtVersion = 0;
  std::string error;
  uint64_t seenRevision = 0;

  // Hold, or Voice while `talk` is true: what was recorded meanwhile.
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
  addInput("talk", "bool");
  addInput("detector", "voiceDetector");
  addOutput("utterance", "audio");
  addOutput("speaking", "bool");
  addOutput("probability", "number");
  addOutput("error", "string");
  addExecOutput("started");
  addExecOutput("ended");
}

PhVoiceActivityNode::~PhVoiceActivityNode() = default;

PhVoiceActivityMode PhVoiceActivityNode::mode() const { return _impl->mode; }
void PhVoiceActivityNode::setMode(PhVoiceActivityMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  notifyPropertyChanged("mode");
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

void PhVoiceActivityNode::onStart() {
  PhGraphNode::onStart();
  _impl->segmenter.reset();
  _impl->built = false;
  _impl->holding = false;
  _impl->held = {};
  _impl->finished.clear();
  _impl->wasSpeaking = false;
  _impl->deaf = false;
}

void PhVoiceActivityNode::process() {
  auto &impl = *_impl;
  // Voice hears through the wired detector, made again when it changes.
  if (impl.mode == PhVoiceActivityMode::Voice) {
    const PhVoiceDetectorNode *wired = phWiredVoiceDetector(*this);
    const std::string from = wired ? wired->getId() : std::string();
    const uint64_t version = wired ? wired->version() : 0;
    if (!impl.built || from != impl.builtFrom || version != impl.builtVersion) {
      impl.built = true;
      impl.builtFrom = from;
      impl.builtVersion = version;
      impl.segmenter.reset();
      impl.error.clear();
      if (!wired) {
        impl.error = "no detector: wire a voice detector node (Energy "
                     "Detector, Silero Detector) into `detector`";
      } else if (auto detector = wired->createDetector(impl.error)) {
        impl.segmenter =
            std::make_unique<PhSpeechSegmenter>(std::move(detector));
      } else if (impl.error.empty()) {
        impl.error = wired->getName() + " has no detector to give";
      }
      impl.wasSpeaking = false;
    }
    if (wired && impl.segmenter) {
      auto params = impl.params;
      params.threshold = wired->threshold();
      impl.segmenter->setParams(params);
    }
  } else {
    impl.built = false;
    impl.segmenter.reset();
    impl.error.clear();
  }

  const PhGraphPort *audio = findInput("audio");
  std::shared_ptr<const PhAudioBuffer> block;
  if (audio && audio->revision() != impl.seenRevision) {
    impl.seenRevision = audio->revision();
    block = audio->value().getAs<PhAudioBuffer>();
    if (block && !block->isValid())
      block.reset();
  }

  // Push to talk: Hold's `listen`, or Voice's `talk`.
  const PhGraphPort *holdPort =
      findInput(impl.mode == PhVoiceActivityMode::Hold ? "listen" : "talk");
  const bool held = holdPort && isTrue(holdPort->value());
  if (impl.mode == PhVoiceActivityMode::Hold || held || impl.holding) {
    if (held && !impl.holding && impl.segmenter)
      impl.segmenter->reset(); // what the detector was hearing is dropped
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
  } else if (!impl.segmenter) {
    // Nothing to hear with; the error says so.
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

  const bool speaking = impl.mode == PhVoiceActivityMode::Hold || impl.holding
                            ? impl.holding
                            : impl.segmenter && impl.segmenter->speaking();
  if (auto *port = findOutput("speaking"))
    port->setValue(PhVariant(speaking));
  if (auto *port = findOutput("probability"))
    port->setValue(
        PhVariant(double(impl.mode == PhVoiceActivityMode::Hold || impl.holding
                             ? (impl.holding ? 1.0f : 0.0f)
                         : impl.segmenter ? impl.segmenter->probability()
                                          : 0.0f)));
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

PH_REGISTRATION {
  PhType<PhVoiceActivityNode> type("VoiceActivityNode");
  type.module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::Description,
                 "Cuts speech out of `audio` an utterance at a time, for "
                 "Speech to Text, with the voice detector wired into "
                 "`detector`.")
      .begin_enum<PhVoiceActivityMode>("VoiceActivityMode")
      .value("Voice", PhVoiceActivityMode::Voice)
      .value("Hold", PhVoiceActivityMode::Hold)
      .end_enum();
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
            "Voice: the detector wired into `detector` decides, while "
            "`listen` is not false (wire an Audio Out's `playing` through a "
            "Not so it does not hear its own voice); while `talk` is true it "
            "records as Hold does, whatever the detector says, and puts it "
            "out as `talk` goes false (push to talk beside hands-free). Hold: "
            "an utterance is what is heard while `listen` is true (push to "
            "talk).")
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
