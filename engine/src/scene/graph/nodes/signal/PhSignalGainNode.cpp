#include "PhSignalGainNode.hpp"
#include "PhReflection.hpp"
#include <bit>
#include <cmath>

namespace {

class GainProcessor : public PhAudioProcessor {
private:
  float _target;
  float _current;
  float _step = 0.0f;

public:
  explicit GainProcessor(float gain) : _target(gain), _current(gain) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    // ~5ms to travel the whole range: short enough to feel immediate, long
    // enough that the waveform bends instead of jumping.
    const double seconds = 0.005;
    _step = static_cast<float>(1.0 / (seconds * std::max(1, setup.sampleRate)));
  }

  void reset() override { _current = _target; }

  void process(const PhAudioProcessBlock &block) override {
    float gain = _current;
    for (int f = 0; f < block.frames; ++f) {
      if (gain < _target)
        gain = std::min(_target, gain + _step);
      else if (gain > _target)
        gain = std::max(_target, gain - _step);
      for (int c = 0; c < block.channels; ++c)
        block.output[c][f] = block.input[c][f] * gain;
    }
    _current = gain;
  }
};

} // namespace

struct PhSignalGainNode::Impl {
  float gain = 1.0f;
};

PhSignalGainNode::PhSignalGainNode() : _impl(std::make_unique<Impl>()) {
  setName("Signal Gain");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
}

PhSignalGainNode::~PhSignalGainNode() = default;

float PhSignalGainNode::gain() const { return _impl->gain; }

void PhSignalGainNode::setGain(float gain) {
  if (_impl->gain == gain)
    return;
  _impl->gain = gain;
  notifyPropertyChanged("gain");
}

std::unique_ptr<PhAudioProcessor> PhSignalGainNode::createProcessor() const {
  return std::make_unique<GainProcessor>(_impl->gain);
}

uint64_t PhSignalGainNode::processorSignature() const {
  return std::bit_cast<uint32_t>(_impl->gain);
}

PH_REGISTRATION {
  PhType<PhSignalGainNode>("SignalGainNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .property(
          "gain", [](const PhSignalGainNode &n) { return n.gain(); },
          [](PhSignalGainNode &n, float v) { n.setGain(v); });
}
