#include "graph/nodes/signal/PhSignalStateVariableNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

// Andrew Simper's form of it ("Solving the continuous SVF equations using
// trapezoidal integration"), whose state is not upset by a new frequency.
class StateVariableProcessor : public PhAudioProcessor {
private:
  struct State {
    double a = 0.0;
    double b = 0.0;
  };
  std::vector<State> _state;
  PhAudioGlide _octave; // the frequency, as heard: in octaves
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _state.assign(static_cast<size_t>(std::max(0, setup.outputChannels / 4)),
                  {});
    _octave.prepare(0.005, _sampleRate);
  }

  void reset() override { std::ranges::fill(_state, State{}); }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<StateVariableProcessor *>(&previous);
    if (!from || from->_state.size() != _state.size())
      return;
    _state.swap(from->_state);
    _octave.takeOver(from->_octave);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort modulation = block.inputPort(1);
    const int channels =
        std::min(static_cast<int>(_state.size()), block.outputPort(0).channels);
    const double k = 1.0 / std::max(0.1f, phParameter(block, 1));
    _octave.setTarget(std::log2(std::max(1.0f, phParameter(block, 0))));

    double worked = -1.0; // the frequency the numbers below are for
    double a1 = 0.0;
    double a2 = 0.0;
    double a3 = 0.0;
    for (int f = 0; f < block.frames; ++f) {
      const double octave = _octave.next();
      for (int c = 0; c < channels; ++c) {
        const float *by = phPinChannel(block, modulation, c);
        const double wanted =
            std::exp2(by ? octave + std::clamp(by[f], -20.0f, 20.0f) : octave);
        const double frequency = std::clamp(wanted, 1.0, _sampleRate * 0.49);
        if (frequency != worked) {
          worked = frequency;
          const double g = std::tan(std::numbers::pi * frequency / _sampleRate);
          a1 = 1.0 / (1.0 + g * (g + k));
          a2 = g * a1;
          a3 = g * a2;
        }
        const float *input = phPinChannel(block, in, c);
        const double x = input ? input[f] : 0.0;
        State &s = _state[static_cast<size_t>(c)];
        const double v3 = x - s.b;
        const double band = a1 * s.a + a2 * v3;
        const double low = s.b + a2 * s.a + a3 * v3;
        s.a = 2.0 * band - s.a;
        s.b = 2.0 * low - s.b;
        const double high = x - k * band - low;
        const std::array parts{low, band * k, high, low + high};
        for (int part = 0; part < 4; ++part)
          block.output[block.outputPort(part).first + c][f] =
              static_cast<float>(parts[static_cast<size_t>(part)]);
      }
    }
  }
};

} // namespace

PhSignalStateVariableNode::PhSignalStateVariableNode()
    : PhSignalSettingsNode("State Variable Filter", {1000.0f, 0.707f}) {
  addSignalInput("in");
  addSignalInput("modulation");
  addSignalOutput("lowPass");
  addSignalOutput("bandPass");
  addSignalOutput("highPass");
  addSignalOutput("notch");
}

std::unique_ptr<PhAudioProcessor>
PhSignalStateVariableNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<StateVariableProcessor>();
}

// One sound swept in many ways is many sounds.
int PhSignalStateVariableNode::outputPortChannels(int,
                                                  std::span<const int> inputs,
                                                  int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
}

PH_REGISTRATION {
  PhType<PhSignalStateVariableNode>("SignalStateVariableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A filter made to be swept, with every part it splits the "
                "sound into at an output of its own. What comes in at "
                "modulation moves its frequency, in octaves.")
      .property("frequency", &PhSignalStateVariableNode::frequency,
                &PhSignalStateVariableNode::setFrequency)
      .meta(PhMeta::Description, "Where it splits the sound.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 24000.0)
      .meta(PhMeta::Step, 10.0)
      .property("resonance", &PhSignalStateVariableNode::resonance,
                &PhSignalStateVariableNode::setResonance)
      .meta(PhMeta::Description, "How much it rings there. 0.707 is flat.")
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 100.0)
      .meta(PhMeta::Step, 0.05);
}
