#include "scene/graph/nodes/audio/PhAudioLevelNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>

struct PhAudioLevelNode::Impl {
  float decay = 0.85f; // peak hold decay per tick (0=instant, 1=never falls)
  float peakHold = 0.0f;
};

PhAudioLevelNode::PhAudioLevelNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Level");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addOutput("rms", "number");
  addOutput("peak", "number");
}

PhAudioLevelNode::~PhAudioLevelNode() = default;

float PhAudioLevelNode::decay() const { return _impl->decay; }
void PhAudioLevelNode::setDecay(float decay) {
  decay = std::clamp(decay, 0.0f, 1.0f);
  if (_impl->decay == decay)
    return;
  _impl->decay = decay;
  notifyPropertyChanged("decay");
}

void PhAudioLevelNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  auto block = ins.empty() ? nullptr : ins[0]->value().getAs<PhAudioBuffer>();

  double rms = 0.0;
  float peak = 0.0f;
  if (block && block->isValid()) {
    const auto &s = block->samples();
    double sumSq = 0.0;
    for (float v : s) {
      sumSq += static_cast<double>(v) * v;
      peak = std::max(peak, std::abs(v));
    }
    rms = std::sqrt(sumSq / static_cast<double>(s.size()));
  }

  _impl->peakHold = std::max(peak, _impl->peakHold * _impl->decay);

  if (!outs.empty())
    outs[0]->setValue(PhVariant(rms));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(static_cast<double>(_impl->peakHold)));
}

PH_REGISTRATION {
  PhType<PhAudioLevelNode>("AudioLevelNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly, true)
      .property(
          "decay", [](const PhAudioLevelNode &n) { return n.decay(); },
          [](PhAudioLevelNode &n, float v) { n.setDecay(v); });
}
