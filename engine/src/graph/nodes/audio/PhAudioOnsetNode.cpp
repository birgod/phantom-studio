#include "graph/nodes/audio/PhAudioOnsetNode.hpp"

#include "audio/PhAudioListening.hpp"
#include "audio/PhAudioOnsets.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

struct PhAudioOnsetNode::Impl {
  // As much as a slow frame lets go by.
  PhAudioListening sound{0.5};
  PhAudioOnsets onsets;
  uint64_t pulse = 0;
};

PhAudioOnsetNode::PhAudioOnsetNode() : _impl(std::make_unique<Impl>()) {
  setName("Onset Detector");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addSignalInput("signal");
  addExecOutput("onset");
  addOutput("strength", "number");
}

PhAudioOnsetNode::~PhAudioOnsetNode() = default;

double PhAudioOnsetNode::sensitivity() const {
  return _impl->onsets.sensitivity;
}
void PhAudioOnsetNode::setSensitivity(double sensitivity) {
  if (!std::isfinite(sensitivity))
    return;
  sensitivity = std::clamp(sensitivity, 0.0, 1.0);
  if (_impl->onsets.sensitivity == sensitivity)
    return;
  _impl->onsets.sensitivity = sensitivity;
  notifyPropertyChanged("sensitivity");
}

double PhAudioOnsetNode::gap() const { return _impl->onsets.gap; }
void PhAudioOnsetNode::setGap(double seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, 0.01, 10.0);
  if (_impl->onsets.gap == seconds)
    return;
  _impl->onsets.gap = seconds;
  notifyPropertyChanged("gap");
}

bool PhAudioOnsetNode::isListener() const {
  return wiredInto("signal") != nullptr;
}

void PhAudioOnsetNode::process() {
  Impl &s = *_impl;
  if (!s.sound.listen(findInput("audio")->value(), isListener()) ||
      s.sound.fresh() == 0)
    return;
  double strongest = -1.0;
  s.onsets.listen(
      s.sound.mono(s.sound.fresh()), s.sound.sampleRate(),
      [&](double strength) { strongest = std::max(strongest, strength); });
  if (strongest < 0.0)
    return;
  findOutput("strength")->setValue(strongest);
  findOutput("onset")->setValue(++s.pulse);
}

std::unique_ptr<PhAudioProcessor>
PhAudioOnsetNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return _impl->sound.createProcessor(setup);
}

void PhAudioOnsetNode::onStart() {
  _impl->sound.start();
  _impl->onsets.reset();
}
void PhAudioOnsetNode::onUpdate(double deltaTime) {
  _impl->sound.pass(deltaTime);
}

PH_REGISTRATION {
  PhType<PhAudioOnsetNode>("AudioOnsetNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::Label, "Onset Detector")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Fires when something begins in a sound: a drum, a note, a "
                "word. It hears what gets louder, in any part of the sound, "
                "more than it just has been doing. Strength is how much of "
                "it there is, 1 out of silence.")
      .property("sensitivity", &PhAudioOnsetNode::sensitivity,
                &PhAudioOnsetNode::setSensitivity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How faint a beginning counts: at 0 only the strongest do.")
      .property("gap", &PhAudioOnsetNode::gap, &PhAudioOnsetNode::setGap)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How soon after one there can be another.");
}
