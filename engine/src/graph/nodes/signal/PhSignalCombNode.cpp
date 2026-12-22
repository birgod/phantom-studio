#include "graph/nodes/signal/PhSignalCombNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr double kLongest = 1.1; // seconds, with room for modulation

class CombProcessor : public PhAudioProcessor {
private:
  PhSignalCombType _type;
  std::vector<float> _line; // one channel after the other
  int _length = 1;
  int _at = 0;
  int _channels = 0;
  int _sampleRate = 48000;
  PhAudioGlide _time;
  PhAudioGlide _gain;

public:
  explicit CombProcessor(PhSignalCombType type) : _type(type) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _channels = std::max(0, setup.outputChannels);
    _length = static_cast<int>(kLongest * _sampleRate) + 4;
    _line.assign(static_cast<size_t>(_length) * _channels, 0.0f);
    _at = 0;
    _time.prepare(0.03, _sampleRate);
    _gain.prepare(0.005, _sampleRate);
  }

  void reset() override { std::ranges::fill(_line, 0.0f); }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<CombProcessor *>(&previous);
    if (!from || from->_line.size() != _line.size())
      return;
    _line.swap(from->_line);
    _at = from->_at;
    _time.takeOver(from->_time);
    _gain.takeOver(from->_gain);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort modulation = block.inputPort(1);
    const int channels = std::min(_channels, block.outputChannels);
    _time.setTarget(phParameter(block, 0) * _sampleRate);
    _gain.setTarget(phParameter(block, 1));

    for (int f = 0; f < block.frames; ++f) {
      const double time = _time.next();
      const auto gain = static_cast<float>(_gain.next());
      for (int c = 0; c < channels; ++c) {
        float *line = _line.data() + static_cast<size_t>(c) * _length;
        const float *by = phPinChannel(block, modulation, c);
        // A sample at the least: what rings on cannot be its own input.
        const double wanted = by ? time + by[f] * _sampleRate : time;
        const double delay =
            wanted > 1.0 ? std::min(wanted, _length - 2.0) : 1.0;
        const int whole = static_cast<int>(delay);
        const auto part = static_cast<float>(delay - whole);
        const int newer = _at >= whole ? _at - whole : _at - whole + _length;
        const int older = newer > 0 ? newer - 1 : _length - 1;
        const float later = line[newer] + (line[older] - line[newer]) * part;

        const float *input = phPinChannel(block, in, c);
        const float x = input ? input[f] : 0.0f;
        switch (_type) {
        case PhSignalCombType::Feedback:
          block.output[c][f] = x + gain * later;
          line[_at] = block.output[c][f];
          break;
        case PhSignalCombType::Feedforward:
          block.output[c][f] = x + gain * later;
          line[_at] = x;
          break;
        case PhSignalCombType::AllPass: {
          const float held = x + gain * later;
          block.output[c][f] = later - gain * held;
          line[_at] = held;
          break;
        }
        }
      }
      _at = _at + 1 < _length ? _at + 1 : 0;
    }
  }
};

} // namespace

PhSignalCombNode::PhSignalCombNode()
    : PhSignalSettingsNode("Comb Filter", {0.01f, 0.7f}) {
  addSignalInput("in");
  addSignalInput("modulation");
  addSignalOutput("out");
}

void PhSignalCombNode::setCombType(PhSignalCombType combType) {
  if (_combType == combType)
    return;
  _combType = combType;
  notifyPropertyChanged("combType");
}

uint64_t PhSignalCombNode::processorSignature() const {
  return static_cast<uint64_t>(_combType);
}

std::unique_ptr<PhAudioProcessor>
PhSignalCombNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<CombProcessor>(_combType);
}

PH_REGISTRATION {
  PhEnum<PhSignalCombType>("SignalCombType")
      .module("Graph")
      .value("Feedback", PhSignalCombType::Feedback)
      .value("Feedforward", PhSignalCombType::Feedforward)
      .value("AllPass", PhSignalCombType::AllPass);

  PhType<PhSignalCombNode>("SignalCombNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "The sound with itself a little later, as short as a "
                "sample: a resonance, a flanger, a string. What comes in at "
                "modulation is added to the time, in seconds.")
      .property("combType", &PhSignalCombNode::combType,
                &PhSignalCombNode::setCombType)
      .meta(PhMeta::Description,
            "Whether the repeats go on (Feedback), there is one "
            "(Feedforward), or they go on with every frequency as loud as "
            "it was (AllPass).")
      .property("time", &PhSignalCombNode::time, &PhSignalCombNode::setTime)
      .meta(PhMeta::Description, "How much later.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.001)
      .property("gain", &PhSignalCombNode::gain, &PhSignalCombNode::setGain)
      .meta(PhMeta::Description,
            "How much of the later sound there is; below 0 it is upside "
            "down.")
      .meta(PhMeta::Min, -0.999)
      .meta(PhMeta::Max, 0.999)
      .meta(PhMeta::Step, 0.01);
}
