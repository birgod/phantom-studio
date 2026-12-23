#include "graph/nodes/signal/PhSignalBiquadNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

// Parameter layout, named once and read by both sides.
constexpr size_t kParamFrequency = 0;
constexpr size_t kParamResonance = 1;
constexpr size_t kParamGain = 2;
constexpr size_t kParamCount = 3;

class BiquadProcessor : public PhAudioProcessor {
private:
  PhSignalFilterType _type;
  int _sampleRate = 48000;

  // What the coefficients below were designed for.
  float _frequency = 0.0f;
  float _q = 0.0f;
  float _gain = 0.0f;

  PhAudioBiquad _filter;
  // One per channel: they are separate signals.
  std::vector<PhAudioBiquad::State> _state;

  // A handful of trig, so it runs when the numbers actually change rather than
  // every block -- but it does run on the audio thread, which is the price of
  // a filter that can be swept.
  void design(float frequency, float resonance, float gain) {
    _frequency = frequency;
    _q = resonance;
    _gain = gain;
    _filter =
        PhAudioBiquad::design(_type, frequency, resonance, gain, _sampleRate);
  }

public:
  explicit BiquadProcessor(PhSignalFilterType type) : _type(type) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    const int channels =
        std::max(0, std::min(setup.inputChannels, setup.outputChannels));
    _state.assign(static_cast<size_t>(channels), {});
    _frequency = 0.0f; // nothing designed yet: the first block will
  }

  void reset() override {
    for (auto &state : _state)
      state = {};
  }

  // What it remembers is samples, so it holds for another type of filter too.
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<BiquadProcessor *>(&previous);
        from && from->_state.size() == _state.size())
      _state.swap(from->_state);
  }

  void process(const PhAudioProcessBlock &block) override {
    const float frequency = phParameter(block, kParamFrequency);
    const float resonance = phParameter(block, kParamResonance);
    const float gain = phParameter(block, kParamGain);
    if (frequency != _frequency || resonance != _q || gain != _gain)
      design(frequency, resonance, gain);

    const int channels = std::min({block.inputChannels, block.outputChannels,
                                   static_cast<int>(_state.size())});
    for (int c = 0; c < channels; ++c) {
      auto &state = _state[c];
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] =
            static_cast<float>(_filter.run(state, block.input[c][f]));
    }

    // A channel the filter was not prepared for is passed through rather than
    // left holding whatever the bus had.
    for (int c = channels; c < block.outputChannels; ++c)
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = c < block.inputChannels ? block.input[c][f] : 0.0f;
  }
};

} // namespace

struct PhSignalBiquadNode::Impl {
  PhSignalFilterType type = PhSignalFilterType::LowPass;
  float frequency = 1000.0f;
  float resonance = 0.707f; // Butterworth: flat, no peak at the corner
  float gain = 0.0f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    const float values[kParamCount] = {frequency, resonance, gain};
    parameters->publish(values, kParamCount);
  }
};

PhSignalBiquadNode::PhSignalBiquadNode() : _impl(std::make_unique<Impl>()) {
  setName("Filter");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalBiquadNode::~PhSignalBiquadNode() = default;

PhSignalFilterType PhSignalBiquadNode::filterType() const {
  return _impl->type;
}
void PhSignalBiquadNode::setFilterType(PhSignalFilterType type) {
  if (_impl->type == type)
    return;
  _impl->type = type;
  notifyPropertyChanged("filterType");
}

float PhSignalBiquadNode::frequency() const { return _impl->frequency; }
void PhSignalBiquadNode::setFrequency(float hz) {
  if (_impl->frequency == hz)
    return;
  _impl->frequency = hz;
  _impl->publish();
  notifyPropertyChanged("frequency");
}

float PhSignalBiquadNode::resonance() const { return _impl->resonance; }
void PhSignalBiquadNode::setResonance(float q) {
  if (_impl->resonance == q)
    return;
  _impl->resonance = q;
  _impl->publish();
  notifyPropertyChanged("resonance");
}

float PhSignalBiquadNode::gain() const { return _impl->gain; }
void PhSignalBiquadNode::setGain(float decibels) {
  decibels = std::isfinite(decibels) ? std::clamp(decibels, -60.0f, 60.0f) : 0;
  if (_impl->gain == decibels)
    return;
  _impl->gain = decibels;
  _impl->publish();
  notifyPropertyChanged("gain");
}

bool PhSignalBiquadNode::hasGain() const {
  return phFilterHasGain(_impl->type);
}

std::unique_ptr<PhAudioProcessor>
PhSignalBiquadNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<BiquadProcessor>(_impl->type);
}

std::shared_ptr<const PhAudioParameters>
PhSignalBiquadNode::parameters() const {
  return _impl->parameters;
}

// Which coefficients get computed, not what goes into them: the type is the
// one setting here that rebuilds.
uint64_t PhSignalBiquadNode::processorSignature() const {
  return static_cast<uint64_t>(_impl->type);
}

PH_REGISTRATION {
  PhType<PhSignalBiquadNode>("SignalBiquadNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .property("filterType", &PhSignalBiquadNode::filterType,
                &PhSignalBiquadNode::setFilterType)
      .property("frequency", &PhSignalBiquadNode::frequency,
                &PhSignalBiquadNode::setFrequency)
      .property("resonance", &PhSignalBiquadNode::resonance,
                &PhSignalBiquadNode::setResonance)
      .property("gain", &PhSignalBiquadNode::gain, &PhSignalBiquadNode::setGain)
      .meta(PhMeta::Description,
            "How far a Peak or a shelf raises its part, or lowers it below 0.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::EditorVisibleWhen, "hasGain")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.5)
      .readOnlyProperty("hasGain", &PhSignalBiquadNode::hasGain)
      .meta(PhMeta::Description, "Whether this type has a gain.")
      .meta(PhMeta::EditorVisible, false);
}
