#include "graph/nodes/signal/PhSignalOscillatorNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

// Parameter layout, named once and read by both sides.
constexpr size_t kParamFrequency = 0;
constexpr size_t kParamAmplitude = 1;
constexpr size_t kParamPulseWidth = 2;
constexpr size_t kParamCount = 3;

// What to take off a jump of 2 at phase 0 so that it holds nothing above what
// the rate can carry, which would be heard as other tones. `step` is how far a
// sample moves the phase; only the sample on either side is changed.
double softenedJump(double phase, double step) {
  step = std::abs(step);
  if (step <= 0.0 || step >= 0.5)
    return 0.0;
  if (phase < step) {
    const double t = phase / step;
    return t + t - t * t - 1.0;
  }
  if (phase > 1.0 - step) {
    const double t = (phase - 1.0) / step;
    return t * t + t + t + 1.0;
  }
  return 0.0;
}

double turn(double phase) { return phase - std::floor(phase); }

class OscillatorProcessor : public PhAudioProcessor {
private:
  PhSignalWaveform _waveform;
  std::vector<double> _phases; // 0..1, one turn per period; of each channel
  bool _begun = false; // before the first sample there is nothing to jump from
  int _sampleRate = 48000;

public:
  explicit OscillatorProcessor(PhSignalWaveform waveform)
      : _waveform(waveform) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _phases.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), 0.0);
  }

  void reset() override {
    std::ranges::fill(_phases, 0.0);
    _begun = false;
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<OscillatorProcessor *>(&previous);
        from && from->_phases.size() == _phases.size()) {
      _phases.swap(from->_phases);
      _begun = from->_begun;
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    // Read once per block, not per sample: the phase has to advance by a
    // steady step within a block, or the pitch wobbles at the block rate.
    const float frequency = phParameter(block, kParamFrequency);
    const float amplitude = phParameter(block, kParamAmplitude);
    const double width = phParameter(block, kParamPulseWidth);
    const bool begun = _begun;
    _begun = true;
    const int channels =
        std::min(block.outputChannels, static_cast<int>(_phases.size()));
    for (int c = 0; c < channels; ++c)
      run(block, c, begun, frequency, amplitude, width);
  }

private:
  // A source overwrites: what is on its input bus is not its business.
  void run(const PhAudioProcessBlock &block, int channel, bool begun,
           float frequency, float amplitude, double width) {
    const float *fm = phPinChannel(block, block.inputPort(0), channel);
    const float *pm = phPinChannel(block, block.inputPort(1), channel);
    double &at = _phases[static_cast<size_t>(channel)];

    for (int f = 0; f < block.frames; ++f) {
      const double step =
          (static_cast<double>(frequency) + (fm ? fm[f] : 0.0f)) / _sampleRate;
      const double phase = pm ? turn(at + pm[f]) : at;
      const double softened = begun || f > 0 ? step : 0.0;
      float value = 0.0f;
      switch (_waveform) {
      case PhSignalWaveform::Sine:
        value = static_cast<float>(
            std::sin(phase * 2.0 * std::numbers::pi_v<double>));
        break;
      case PhSignalWaveform::Triangle:
        value = static_cast<float>(4.0 * std::abs(phase - 0.5) - 1.0);
        break;
      case PhSignalWaveform::Sawtooth:
        value = static_cast<float>(2.0 * phase - 1.0 -
                                   softenedJump(phase, softened));
        break;
      case PhSignalWaveform::Square:
        value = static_cast<float>((phase < width ? 1.0 : -1.0) +
                                   softenedJump(phase, softened) -
                                   softenedJump(turn(phase - width), softened));
        break;
      }
      block.output[channel][f] = value * amplitude;
      at = std::isfinite(step) ? turn(at + step) : 0.0;
    }
  }
};

} // namespace

struct PhSignalOscillatorNode::Impl {
  PhSignalWaveform waveform = PhSignalWaveform::Sine;
  float frequency = 440.0f;
  float amplitude = 0.5f;
  float pulseWidth = 0.5f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    const float values[kParamCount] = {frequency, amplitude, pulseWidth};
    parameters->publish(values, kParamCount);
  }
};

PhSignalOscillatorNode::PhSignalOscillatorNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Oscillator");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("fm");
  addSignalInput("pm");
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

float PhSignalOscillatorNode::pulseWidth() const { return _impl->pulseWidth; }
void PhSignalOscillatorNode::setPulseWidth(float width) {
  width = std::isfinite(width) ? std::clamp(width, 0.01f, 0.99f) : 0.5f;
  if (_impl->pulseWidth == width)
    return;
  _impl->pulseWidth = width;
  _impl->publish();
  notifyPropertyChanged("pulseWidth");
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

// A tone has no left and right until something places it; a frequency for each
// of many channels is a tone in each.
int PhSignalOscillatorNode::outputPortChannels(int, std::span<const int> inputs,
                                               int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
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
      .typeMeta(PhMeta::Description,
                "Makes a tone. What comes in at fm is added to its frequency, "
                "in hertz, and at pm to its phase, in turns. Many channels "
                "coming in are as many tones.")
      .property("waveform", &PhSignalOscillatorNode::waveform,
                &PhSignalOscillatorNode::setWaveform)
      .property("frequency", &PhSignalOscillatorNode::frequency,
                &PhSignalOscillatorNode::setFrequency)
      .meta(PhMeta::Unit, "Hz")
      .property("pulseWidth", &PhSignalOscillatorNode::pulseWidth,
                &PhSignalOscillatorNode::setPulseWidth)
      .meta(PhMeta::Description, "How much of a period a square is up.")
      .meta(PhMeta::EditorVisibleWhen, "waveform")
      .meta(PhMeta::EditorVisibleEquals, PhSignalWaveform::Square)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 0.99)
      .meta(PhMeta::Step, 0.01)
      .property("amplitude", &PhSignalOscillatorNode::amplitude,
                &PhSignalOscillatorNode::setAmplitude);
}
