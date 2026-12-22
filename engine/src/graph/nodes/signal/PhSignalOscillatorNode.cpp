#include "graph/nodes/signal/PhSignalOscillatorNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

// Parameter layout, named once and read by both sides.
constexpr size_t kParamFrequency = 0;
constexpr size_t kParamAmplitude = 1;
constexpr size_t kParamCount = 2;

class OscillatorProcessor : public PhAudioProcessor {
private:
  PhSignalWaveform _waveform;
  double _phase = 0.0; // 0..1, one turn per period
  int _sampleRate = 48000;

public:
  explicit OscillatorProcessor(PhSignalWaveform waveform)
      : _waveform(waveform) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }

  void reset() override { _phase = 0.0; }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<OscillatorProcessor *>(&previous))
      _phase = from->_phase;
  }

  void process(const PhAudioProcessBlock &block) override {
    // Read once per block, not per sample: the phase has to advance by a
    // steady step within a block, or the pitch wobbles at the block rate.
    const float frequency = block.params ? block.params[kParamFrequency] : 0.0f;
    const float amplitude = block.params ? block.params[kParamAmplitude] : 0.0f;
    const double step = static_cast<double>(frequency) / _sampleRate;

    for (int f = 0; f < block.frames; ++f) {
      float value = 0.0f;
      switch (_waveform) {
      case PhSignalWaveform::Sine:
        value = static_cast<float>(
            std::sin(_phase * 2.0 * std::numbers::pi_v<double>));
        break;
      case PhSignalWaveform::Triangle:
        value = static_cast<float>(4.0 * std::abs(_phase - 0.5) - 1.0);
        break;
      case PhSignalWaveform::Sawtooth:
        value = static_cast<float>(2.0 * _phase - 1.0);
        break;
      case PhSignalWaveform::Square:
        value = _phase < 0.5 ? 1.0f : -1.0f;
        break;
      }
      value *= amplitude;

      // A source overwrites: what is on its input bus is not its business.
      for (int c = 0; c < block.outputChannels; ++c)
        block.output[c][f] = value;

      _phase += step;
      if (_phase >= 1.0)
        _phase -= std::floor(_phase);
    }
  }
};

} // namespace

struct PhSignalOscillatorNode::Impl {
  PhSignalWaveform waveform = PhSignalWaveform::Sine;
  float frequency = 440.0f;
  float amplitude = 0.5f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    const float values[kParamCount] = {frequency, amplitude};
    parameters->publish(values, kParamCount);
  }
};

PhSignalOscillatorNode::PhSignalOscillatorNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Oscillator");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
  _impl->publish();
}

PhSignalOscillatorNode::~PhSignalOscillatorNode() = default;

PhSignalWaveform PhSignalOscillatorNode::waveform() const {
  return _impl->waveform;
}
void PhSignalOscillatorNode::setWaveform(PhSignalWaveform waveform) {
  if (_impl->waveform == waveform)
    return;
  _impl->waveform = waveform;
  notifyPropertyChanged("waveform");
}

float PhSignalOscillatorNode::frequency() const { return _impl->frequency; }
void PhSignalOscillatorNode::setFrequency(float hz) {
  if (_impl->frequency == hz)
    return;
  _impl->frequency = hz;
  _impl->publish();
  notifyPropertyChanged("frequency");
}

float PhSignalOscillatorNode::amplitude() const { return _impl->amplitude; }
void PhSignalOscillatorNode::setAmplitude(float amplitude) {
  if (_impl->amplitude == amplitude)
    return;
  _impl->amplitude = amplitude;
  _impl->publish();
  notifyPropertyChanged("amplitude");
}

std::unique_ptr<PhAudioProcessor>
PhSignalOscillatorNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<OscillatorProcessor>(_impl->waveform);
}

std::shared_ptr<const PhAudioParameters>
PhSignalOscillatorNode::parameters() const {
  return _impl->parameters;
}

// The waveform is which code runs, not a number it runs on, so it is the one
// setting here that rebuilds.
uint64_t PhSignalOscillatorNode::processorSignature() const {
  return static_cast<uint64_t>(_impl->waveform);
}

int PhSignalOscillatorNode::outputChannels(int, int) const {
  return 1; // a tone has no left and right until something places it
}

PH_REGISTRATION {
  PhEnum<PhSignalWaveform>("SignalWaveform")
      .module("Graph")
      .value("Sine", PhSignalWaveform::Sine)
      .value("Triangle", PhSignalWaveform::Triangle)
      .value("Sawtooth", PhSignalWaveform::Sawtooth)
      .value("Square", PhSignalWaveform::Square);

  PhType<PhSignalOscillatorNode>("SignalOscillatorNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .property("waveform", &PhSignalOscillatorNode::waveform,
                &PhSignalOscillatorNode::setWaveform)
      .property("frequency", &PhSignalOscillatorNode::frequency,
                &PhSignalOscillatorNode::setFrequency)
      .property("amplitude", &PhSignalOscillatorNode::amplitude,
                &PhSignalOscillatorNode::setAmplitude);
}
