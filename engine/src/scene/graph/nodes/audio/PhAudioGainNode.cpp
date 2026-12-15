#include "scene/graph/nodes/audio/PhAudioGainNode.hpp"

#include "audio/PhAudioBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <vector>

struct PhAudioGainNode::Impl {
  float gain = 1.0f;
};

PhAudioGainNode::PhAudioGainNode() : _impl(std::make_unique<Impl>()) {
  setName("Audio Gain");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("audio", "audio");
  addOutput("audio", "audio");
}

PhAudioGainNode::~PhAudioGainNode() = default;

float PhAudioGainNode::gain() const { return _impl->gain; }
void PhAudioGainNode::setGain(float gain) {
  if (_impl->gain == gain)
    return;
  _impl->gain = gain;
  notifyPropertyChanged("gain");
}

void PhAudioGainNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  auto block = ins.empty() ? nullptr : ins[0]->value().getAs<PhAudioBuffer>();

  std::shared_ptr<PhAudioBuffer> out;
  if (block && block->isValid()) {
    std::vector<float> scaled = block->samples();
    for (float &v : scaled)
      v *= _impl->gain;
    out = std::make_shared<PhAudioBuffer>(std::move(scaled), block->channels(),
                                          block->sampleRate(), block->ptsNs());
  }
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhAudioGainNode>("AudioGainNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Audio")
      .type_meta(PhMeta::LiveOnly, true)
      .property(
          "gain", [](const PhAudioGainNode &n) { return n.gain(); },
          [](PhAudioGainNode &n, float v) { n.setGain(v); });
}
