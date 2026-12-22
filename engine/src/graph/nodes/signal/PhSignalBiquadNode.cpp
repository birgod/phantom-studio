#include "graph/nodes/signal/PhSignalBiquadNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

// Parameter layout, named once and read by both sides.
constexpr size_t kParamFrequency = 0;
constexpr size_t kParamResonance = 1;
constexpr size_t kParamCount = 2;

class BiquadProcessor : public PhAudioProcessor {
private:
  PhSignalFilterType _type;
  int _sampleRate = 48000;

  // What the coefficients below were designed for.
  float _frequency = 0.0f;
  float _q = 0.0f;

  // Direct form I coefficients, already normalised by a0.
  double _b0 = 1.0, _b1 = 0.0, _b2 = 0.0, _a1 = 0.0, _a2 = 0.0;

  struct State {
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
  };
  std::vector<State> _state; // one per channel: they are separate signals

  // A handful of trig, so it runs when the numbers actually change rather than
  // every block -- but it does run on the audio thread, which is the price of
  // a filter that can be swept.
  void design(float frequency, float q) {
    _frequency = frequency;
    _q = std::max(0.0001f, q);

    // Above Nyquist there is no filter to design, so clamp rather than emit
    // coefficients that ring.
    const double rate = _sampleRate;
    const double freq =
        std::clamp(static_cast<double>(_frequency), 1.0, rate * 0.49);
    const double w0 = 2.0 * std::numbers::pi_v<double> * freq / rate;
    const double cosW0 = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * _q);

    double b0 = 0.0, b1 = 0.0, b2 = 0.0;
    const double a0 = 1.0 + alpha;
    const double a1 = -2.0 * cosW0;
    const double a2 = 1.0 - alpha;

    switch (_type) {
    case PhSignalFilterType::LowPass:
      b0 = (1.0 - cosW0) / 2.0;
      b1 = 1.0 - cosW0;
      b2 = b0;
      break;
    case PhSignalFilterType::HighPass:
      b0 = (1.0 + cosW0) / 2.0;
      b1 = -(1.0 + cosW0);
      b2 = b0;
      break;
    case PhSignalFilterType::BandPass:
      b0 = alpha;
      b1 = 0.0;
      b2 = -alpha;
      break;
    case PhSignalFilterType::Notch:
      b0 = 1.0;
      b1 = -2.0 * cosW0;
      b2 = 1.0;
      break;
    }

    _b0 = b0 / a0;
    _b1 = b1 / a0;
    _b2 = b2 / a0;
    _a1 = a1 / a0;
    _a2 = a2 / a0;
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
    for (State &state : _state)
      state = {};
  }

  // What it remembers is samples, so it holds for another type of filter too.
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<BiquadProcessor *>(&previous);
        from && from->_state.size() == _state.size())
      _state.swap(from->_state);
  }

  void process(const PhAudioProcessBlock &block) override {
    const float frequency = block.params ? block.params[kParamFrequency] : 0.0f;
    const float resonance = block.params ? block.params[kParamResonance] : 0.0f;
    if (frequency != _frequency || resonance != _q)
      design(frequency, resonance);

    const int channels = std::min({block.inputChannels, block.outputChannels,
                                   static_cast<int>(_state.size())});
    for (int c = 0; c < channels; ++c) {
      State &s = _state[c];
      for (int f = 0; f < block.frames; ++f) {
        const double x = block.input[c][f];
        const double y =
            _b0 * x + _b1 * s.x1 + _b2 * s.x2 - _a1 * s.y1 - _a2 * s.y2;
        s.x2 = s.x1;
        s.x1 = x;
        s.y2 = s.y1;
        s.y1 = y;
        block.output[c][f] = static_cast<float>(y);
      }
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
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    const float values[kParamCount] = {frequency, resonance};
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
  PhEnum<PhSignalFilterType>("SignalFilterType")
      .module("Graph")
      .value("LowPass", PhSignalFilterType::LowPass)
      .value("HighPass", PhSignalFilterType::HighPass)
      .value("BandPass", PhSignalFilterType::BandPass)
      .value("Notch", PhSignalFilterType::Notch);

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
                &PhSignalBiquadNode::setResonance);
}
