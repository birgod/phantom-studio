#include "graph/nodes/signal/PhSignalGainNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Parameter layout. One index, named once, read by both sides.
constexpr size_t kParamGain = 0;
constexpr size_t kParamCount = 1;

class GainProcessor : public PhAudioProcessor {
private:
  float _current = 1.0f;
  float _step = 0.0f;
  bool _started = false;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    // ~5ms to travel the whole range: short enough to feel immediate, long
    // enough that the waveform bends instead of jumping.
    const double seconds = 0.005;
    _step = static_cast<float>(1.0 / (seconds * std::max(1, setup.sampleRate)));
    _started = false;
  }

  void reset() override { _started = false; }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<GainProcessor *>(&previous)) {
      _current = from->_current;
      _started = from->_started;
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const float target = block.params ? block.params[kParamGain] : 1.0f;
    if (!_started) {
      // A processor starts where it was asked to be. Only later changes ramp;
      // fading up from zero at every rebuild would be a rebuild you can hear.
      _current = target;
      _started = true;
    }

    const int channels = std::min(block.inputChannels, block.outputChannels);
    float gain = _current;
    for (int f = 0; f < block.frames; ++f) {
      if (gain < target)
        gain = std::min(target, gain + _step);
      else if (gain > target)
        gain = std::max(target, gain - _step);
      for (int c = 0; c < channels; ++c)
        block.output[c][f] = block.input[c][f] * gain;
    }
    _current = gain;

    for (int c = channels; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

} // namespace

struct PhSignalGainNode::Impl {
  float gain = 1.0f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    const float values[kParamCount] = {gain};
    parameters->publish(values, kParamCount);
  }
};

PhSignalGainNode::PhSignalGainNode() : _impl(std::make_unique<Impl>()) {
  setName("Signal Gain");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalGainNode::~PhSignalGainNode() = default;

float PhSignalGainNode::gain() const { return _impl->gain; }

void PhSignalGainNode::setGain(float gain) {
  if (_impl->gain == gain)
    return;
  _impl->gain = gain;
  _impl->publish();
  notifyPropertyChanged("gain");
}

std::unique_ptr<PhAudioProcessor>
PhSignalGainNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<GainProcessor>();
}

std::shared_ptr<const PhAudioParameters> PhSignalGainNode::parameters() const {
  return _impl->parameters;
}

PH_REGISTRATION {
  PhType<PhSignalGainNode>("SignalGainNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .property("gain", &PhSignalGainNode::gain, &PhSignalGainNode::setGain);
}
