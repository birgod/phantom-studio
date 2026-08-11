#include "PhSignalOscillatorNode.hpp"
#include "PhReflection.hpp"
#include <bit>
#include <cmath>
#include <numbers>

namespace {

class OscillatorProcessor : public PhAudioProcessor {
private:
  PhSignalWaveform _waveform;
  float _frequency;
  float _amplitude;
  double _phase = 0.0; // 0..1, one turn per period
  double _step = 0.0;

public:
  OscillatorProcessor(PhSignalWaveform waveform, float frequency,
                      float amplitude)
      : _waveform(waveform), _frequency(frequency), _amplitude(amplitude) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _step = static_cast<double>(_frequency) / std::max(1, setup.sampleRate);
  }

  void reset() override { _phase = 0.0; }

  void process(const PhAudioProcessBlock &block) override {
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
      value *= _amplitude;

      // A source overwrites: what is on its input bus is not its business.
      for (int c = 0; c < block.channels; ++c)
        block.output[c][f] = value;

      _phase += _step;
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
};

PhSignalOscillatorNode::PhSignalOscillatorNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Oscillator");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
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
  notifyPropertyChanged("frequency");
}

float PhSignalOscillatorNode::amplitude() const { return _impl->amplitude; }
void PhSignalOscillatorNode::setAmplitude(float amplitude) {
  if (_impl->amplitude == amplitude)
    return;
  _impl->amplitude = amplitude;
  notifyPropertyChanged("amplitude");
}

std::unique_ptr<PhAudioProcessor>
PhSignalOscillatorNode::createProcessor() const {
  return std::make_unique<OscillatorProcessor>(
      _impl->waveform, _impl->frequency, _impl->amplitude);
}

uint64_t PhSignalOscillatorNode::processorSignature() const {
  uint64_t seed = static_cast<uint64_t>(_impl->waveform);
  seed = (seed << 32) ^ std::bit_cast<uint32_t>(_impl->frequency);
  return seed ^
         (static_cast<uint64_t>(std::bit_cast<uint32_t>(_impl->amplitude))
          << 16);
}

PH_REGISTRATION {
  PhEnum<PhSignalWaveform>("SignalWaveform")
      .module("SceneGraph")
      .value("Sine", PhSignalWaveform::Sine)
      .value("Triangle", PhSignalWaveform::Triangle)
      .value("Sawtooth", PhSignalWaveform::Sawtooth)
      .value("Square", PhSignalWaveform::Square);

  PhType<PhSignalOscillatorNode>("SignalOscillatorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .property("waveform", &PhSignalOscillatorNode::waveform,
                &PhSignalOscillatorNode::setWaveform)
      .property("frequency", &PhSignalOscillatorNode::frequency,
                &PhSignalOscillatorNode::setFrequency)
      .property("amplitude", &PhSignalOscillatorNode::amplitude,
                &PhSignalOscillatorNode::setAmplitude);
}
