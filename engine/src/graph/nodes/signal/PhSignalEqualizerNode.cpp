#include "graph/nodes/signal/PhSignalEqualizerNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {

constexpr size_t kBands = PhAudioFilterCurve::kMostBands;
constexpr size_t kSections = PhAudioFilterBand::kMostSections;

// The gain of all, and then these of each band.
enum BandParameter : size_t { kType, kFrequency, kGain, kQ, kSlope, kPerBand };
constexpr size_t kParamCount = 1 + kBands * kPerBand;
static_assert(kParamCount <= PhAudioParameters::kMaxCount);

class EqualizerProcessor : public PhAudioProcessor {
private:
  struct Band {
    PhAudioFilterBand wanted;
    PhAudioFilterBand heard; // on its way there
    std::array<PhAudioBiquad, kSections> sections;
    size_t count = 0;
    double amount = 0.0; // how much of it is heard: it comes and goes
    bool isOn = false;
  };
  using BandState = std::array<PhAudioBiquad::State, kSections>;

  std::array<Band, kBands> _bands;
  std::vector<BandState> _states; // a channel's bands, then the next one's
  PhAudioGlide _gain;
  double _fade = 1.0; // of an amount, a frame
  int _channels = 0;
  int _sampleRate = 48000;
  bool _started = false;

  BandState &state(int channel, size_t band) {
    return _states[static_cast<size_t>(channel) * kBands + band];
  }

  void read(const PhAudioProcessBlock &block) {
    // A block nearer to where it was last put; the first one there at once.
    const auto pull = static_cast<float>(
        1.0 - std::exp(-block.frames / (0.015 * _sampleRate)));
    for (size_t i = 0; i < kBands; ++i) {
      Band &band = _bands[i];
      const auto number = [&](BandParameter which) {
        return phParameter(block, 1 + i * kPerBand + which);
      };
      // No slope: there is no such band, or it is off. It goes as it was.
      band.isOn = number(kSlope) > 0.0f;
      if (band.isOn) {
        band.wanted.type =
            static_cast<PhAudioFilterType>(static_cast<int>(number(kType)));
        band.wanted.frequency = number(kFrequency);
        band.wanted.gain = number(kGain);
        band.wanted.q = number(kQ);
        band.wanted.slope = static_cast<int>(number(kSlope));
      }
      if (!_started)
        band.amount = band.isOn ? 1.0 : 0.0;
      if (!band.isOn && band.amount == 0.0)
        continue;

      PhAudioFilterBand next = band.wanted;
      if (_started && band.count > 0 && band.amount > 0.0) {
        const auto toward = [pull](float from, float to) {
          const float at = from + (to - from) * pull;
          return std::abs(to - at) < 1e-4f * (1.0f + std::abs(to)) ? to : at;
        };
        // In octaves, as it is heard.
        next.frequency = std::exp2(toward(std::log2(band.heard.frequency),
                                          std::log2(band.wanted.frequency)));
        if (std::abs(next.frequency / band.wanted.frequency - 1.0f) < 1e-3f)
          next.frequency = band.wanted.frequency;
        next.gain = toward(band.heard.gain, band.wanted.gain);
        next.q = toward(band.heard.q, band.wanted.q);
      }
      if (band.count > 0 && next == band.heard)
        continue;
      band.heard = next;
      band.count = next.design(band.sections, _sampleRate);
    }
    _started = true;
  }

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _channels = std::max(0, setup.outputChannels);
    _states.assign(static_cast<size_t>(_channels) * kBands, {});
    _bands = {};
    _gain.prepare(0.005, _sampleRate);
    _fade = 1.0 / (0.01 * _sampleRate);
    _started = false;
  }

  void reset() override { std::ranges::fill(_states, BandState{}); }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<EqualizerProcessor *>(&previous);
    if (!from || from->_channels != _channels)
      return;
    _states.swap(from->_states);
    _bands = from->_bands;
    _gain.takeOver(from->_gain);
    _started = from->_started;
  }

  void process(const PhAudioProcessBlock &block) override {
    read(block);
    const PhAudioPort in = block.inputPort(0);
    const int channels = std::min(_channels, block.outputChannels);
    for (int c = 0; c < channels; ++c) {
      const float *input = phPinChannel(block, in, c);
      for (int f = 0; f < block.frames; ++f)
        block.output[c][f] = input ? input[f] : 0.0f;
    }

    for (size_t i = 0; i < kBands; ++i) {
      Band &band = _bands[i];
      const double wanted = band.isOn ? 1.0 : 0.0;
      if (band.amount == 0.0 && wanted == 0.0)
        continue;
      const double from = band.amount;
      const double step = wanted > from ? _fade : -_fade;
      for (int c = 0; c < channels; ++c) {
        BandState &states = state(c, i);
        float *sound = block.output[c];
        for (int f = 0; f < block.frames; ++f) {
          const double x = sound[f];
          double y = x;
          for (size_t s = 0; s < band.count; ++s)
            y = band.sections[s].run(states[s], y);
          const double amount =
              from == wanted ? wanted
                             : std::clamp(from + step * (f + 1), 0.0, 1.0);
          sound[f] = static_cast<float>(x + (y - x) * amount);
        }
      }
      if (from != wanted)
        band.amount = std::clamp(from + step * block.frames, 0.0, 1.0);
      // Gone: when it comes back it begins anew.
      if (band.amount == 0.0) {
        band.count = 0;
        for (int c = 0; c < channels; ++c)
          state(c, i) = {};
      }
    }

    _gain.setTarget(phDecibelsToGain(phParameter(block, 0)));
    for (int f = 0; f < block.frames; ++f) {
      const auto gain = static_cast<float>(_gain.next());
      for (int c = 0; c < channels; ++c)
        block.output[c][f] *= gain;
    }
  }
};

} // namespace

struct PhSignalEqualizerNode::Impl {
  // Flat, with a band where one is most often wanted.
  PhAudioFilterCurve curve{
      {{PhAudioFilterType::LowShelf, 100.0f, 0.0f, 0.707f},
       {PhAudioFilterType::Peak, 500.0f, 0.0f, 1.0f},
       {PhAudioFilterType::Peak, 2500.0f, 0.0f, 1.0f},
       {PhAudioFilterType::HighShelf, 8000.0f, 0.0f, 0.707f}}};
  float gain = 0.0f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    std::array<float, kParamCount> values{};
    values[0] = gain;
    for (size_t i = 0; i < curve.bands().size(); ++i) {
      const PhAudioFilterBand &band = curve.bands()[i];
      float *own = values.data() + 1 + i * kPerBand;
      own[kType] = static_cast<float>(band.type);
      own[kFrequency] = band.frequency;
      own[kGain] = band.gain;
      own[kQ] = band.q;
      own[kSlope] = band.enabled ? static_cast<float>(band.slope) : 0.0f;
    }
    parameters->publish(values.data(), values.size());
  }
};

PhSignalEqualizerNode::PhSignalEqualizerNode()
    : PhSignalGraphNode("Equalizer"), _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalEqualizerNode::~PhSignalEqualizerNode() = default;

const PhAudioFilterCurve &PhSignalEqualizerNode::curve() const {
  return _impl->curve;
}
void PhSignalEqualizerNode::setCurve(const PhAudioFilterCurve &curve) {
  if (_impl->curve == curve)
    return;
  _impl->curve = curve;
  _impl->publish();
  notifyPropertyChanged("curve");
}

float PhSignalEqualizerNode::gain() const { return _impl->gain; }
void PhSignalEqualizerNode::setGain(float decibels) {
  if (!std::isfinite(decibels))
    return;
  decibels = std::clamp(decibels, -60.0f, 24.0f);
  if (_impl->gain == decibels)
    return;
  _impl->gain = decibels;
  _impl->publish();
  notifyPropertyChanged("gain");
}

std::unique_ptr<PhAudioProcessor>
PhSignalEqualizerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<EqualizerProcessor>();
}

std::shared_ptr<const PhAudioParameters>
PhSignalEqualizerNode::parameters() const {
  return _impl->parameters;
}

PH_REGISTRATION {
  PhType<PhSignalEqualizerNode>("SignalEqualizerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Raises and lowers parts of a sound, by a curve that is drawn "
                "over its frequencies: up to 12 filters, one after the other.")
      .property("curve", &PhSignalEqualizerNode::curve,
                &PhSignalEqualizerNode::setCurve)
      .meta(PhMeta::Description,
            "How much each frequency is raised or lowered, and the filters "
            "that do it.")
      .property("gain", &PhSignalEqualizerNode::gain,
                &PhSignalEqualizerNode::setGain)
      .meta(PhMeta::Description, "How much all of it is raised afterwards.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5);
}
