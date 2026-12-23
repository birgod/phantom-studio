#include "graph/nodes/signal/PhSignalBandNodes.hpp"

#include "audio/dsp/PhAudioCrossover.hpp"
#include "audio/dsp/PhAudioDynamics.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace {

// The corners on their way to where they were last put, in octaves.
class Corners {
private:
  std::array<PhAudioGlide, PhAudioCrossover::kMostBands> _octaves;

public:
  void prepare(int blockSize, int sampleRate) {
    // Moved once a block.
    for (PhAudioGlide &octave : _octaves)
      octave.prepare(0.015, std::max(1, sampleRate / std::max(1, blockSize)));
  }
  void takeOver(const Corners &previous) {
    for (size_t i = 0; i < _octaves.size(); ++i)
      _octaves[i].takeOver(previous._octaves[i]);
  }
  double next(size_t corner, float frequency) {
    _octaves[corner].setTarget(std::log2(std::max(1.0f, frequency)));
    return std::exp2(_octaves[corner].next());
  }
};

class CrossoverProcessor : public PhAudioProcessor {
private:
  PhAudioCrossover _split;
  Corners _corners;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _split.prepare(setup.outputChannels / 2, 2, setup.sampleRate);
    _corners.prepare(setup.blockSize, setup.sampleRate);
  }
  void reset() override { _split.reset(); }
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<CrossoverProcessor *>(&previous)) {
      _split.takeOver(from->_split);
      _corners.takeOver(from->_corners);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const std::array ports{block.outputPort(0), block.outputPort(1)};
    const double corner = _corners.next(0, phParameter(block, 0));
    _split.setCorners({&corner, 1});
    const int channels =
        std::min({_split.channels(), ports[0].channels, ports[1].channels});
    for (int c = 0; c < channels; ++c) {
      const float *input = phPinChannel(block, in, c);
      for (int f = 0; f < block.frames; ++f) {
        std::array<double, 2> parts{};
        _split.split(c, input ? input[f] : 0.0, parts.data());
        for (size_t p = 0; p < parts.size(); ++p)
          block.output[ports[p].first + c][f] = static_cast<float>(parts[p]);
      }
    }
  }
};

constexpr size_t kMostBands = PhAudioCrossover::kMostBands;

// The knee and the solo, and then these of each band.
enum BandParameter : size_t {
  kUpTo,
  kThreshold,
  kRatio,
  kAttack,
  kRelease,
  kMakeup,
  kPerBand
};
constexpr size_t kFirstBand = 2;
constexpr size_t kParamCount = kFirstBand + kMostBands * kPerBand;
static_assert(kParamCount <= PhAudioParameters::kMaxCount);

class MultibandCompressorProcessor : public PhAudioProcessor {
private:
  struct Band {
    PhAudioReduction reduction;
    PhAudioReduction::Settings settings;
    PhAudioGlide makeup;
    PhAudioGlide heard; // 0 while another is heard alone
  };

  PhAudioCrossover _split;
  Corners _corners;
  std::array<Band, kMostBands> _bands;
  std::vector<double> _parts; // a frame's: a channel's bands, then the next's
  int _count;
  int _sampleRate = 48000;

public:
  explicit MultibandCompressorProcessor(int count) : _count(count) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _split.prepare(setup.outputChannels, _count, _sampleRate);
    _corners.prepare(setup.blockSize, _sampleRate);
    _parts.assign(static_cast<size_t>(_split.channels() * _split.bands()), 0.0);
    for (Band &band : _bands) {
      band.reduction = {};
      band.makeup.prepare(0.005, _sampleRate);
      band.heard.prepare(0.005, _sampleRate);
    }
  }

  void reset() override {
    _split.reset();
    for (Band &band : _bands)
      band.reduction = {};
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<MultibandCompressorProcessor *>(&previous);
    if (!from || from->_count != _count)
      return;
    _split.takeOver(from->_split);
    _corners.takeOver(from->_corners);
    for (size_t i = 0; i < _bands.size(); ++i) {
      _bands[i].reduction = from->_bands[i].reduction;
      _bands[i].makeup.takeOver(from->_bands[i].makeup);
      _bands[i].heard.takeOver(from->_bands[i].heard);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const auto count = static_cast<size_t>(_split.bands());
    const int solo = static_cast<int>(phParameter(block, 1));
    std::array<double, kMostBands> corners{};
    for (size_t i = 0; i < count; ++i) {
      Band &band = _bands[i];
      const auto number = [&](BandParameter which) {
        return phParameter(block, kFirstBand + i * kPerBand + which);
      };
      band.settings = {
          .threshold = number(kThreshold),
          .ratio = number(kRatio),
          .knee = phParameter(block, 0),
          .attack = phApproach(number(kAttack), _sampleRate),
          .release = phApproach(number(kRelease), _sampleRate),
      };
      band.makeup.setTarget(number(kMakeup));
      const bool isHeard = solo < 1 || solo > static_cast<int>(count) ||
                           solo == static_cast<int>(i) + 1;
      band.heard.setTarget(isHeard ? 1.0 : 0.0);
      corners[i] = _corners.next(i, number(kUpTo));
    }
    _split.setCorners({corners.data(), count - 1});

    const PhAudioPort in = block.inputPort(0);
    const int channels = std::min(_split.channels(), block.outputChannels);
    for (int f = 0; f < block.frames; ++f) {
      for (int c = 0; c < channels; ++c) {
        const float *input = phPinChannel(block, in, c);
        _split.split(c, input ? input[f] : 0.0,
                     _parts.data() + static_cast<size_t>(c) * count);
        block.output[c][f] = 0.0f;
      }
      for (size_t i = 0; i < count; ++i) {
        Band &band = _bands[i];
        // The channels together, or the sound would move from side to side.
        double peak = 0.0;
        for (int c = 0; c < channels; ++c)
          peak = std::max(peak,
                          std::abs(_parts[static_cast<size_t>(c) * count + i]));
        const double reduction = band.reduction.next(
            phGainToDecibels(static_cast<float>(peak)), band.settings);
        const double gain =
            band.heard.next() * phDecibelsToGain(static_cast<float>(
                                    reduction + band.makeup.next()));
        for (int c = 0; c < channels; ++c)
          block.output[c][f] += static_cast<float>(
              _parts[static_cast<size_t>(c) * count + i] * gain);
      }
    }
  }
};

} // namespace

PhSignalCrossoverNode::PhSignalCrossoverNode()
    : PhSignalSettingsNode("Crossover", {1000.0f}) {
  addSignalInput("in");
  addSignalOutput("low");
  addSignalOutput("high");
}

std::unique_ptr<PhAudioProcessor>
PhSignalCrossoverNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<CrossoverProcessor>();
}

struct PhSignalMultibandCompressorNode::Impl {
  // The lower, the longer a swing of it takes, and so what follows it.
  std::vector<PhSignalCompressorBand> bands{
      {.upTo = 120.0f, .attack = 0.03f, .release = 0.25f},
      {.upTo = 1000.0f, .attack = 0.02f, .release = 0.15f},
      {.upTo = 6000.0f, .attack = 0.01f, .release = 0.1f},
      {.upTo = 20000.0f, .attack = 0.005f, .release = 0.08f},
  };
  float knee = 6.0f;
  int solo = 0;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(kParamCount);

  void publish() const {
    std::array<float, kParamCount> values{};
    values[0] = knee;
    values[1] = static_cast<float>(solo);
    for (size_t i = 0; i < bands.size(); ++i) {
      const PhSignalCompressorBand &band = bands[i];
      float *own = values.data() + kFirstBand + i * kPerBand;
      own[kUpTo] = band.upTo;
      own[kThreshold] = band.threshold;
      own[kRatio] = band.ratio;
      own[kAttack] = band.attack;
      own[kRelease] = band.release;
      own[kMakeup] = band.makeup;
    }
    parameters->publish(values.data(), values.size());
  }
};

PhSignalMultibandCompressorNode::PhSignalMultibandCompressorNode()
    : PhSignalGraphNode("Multiband Compressor"),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
  _impl->publish();
}

PhSignalMultibandCompressorNode::~PhSignalMultibandCompressorNode() = default;

const std::vector<PhSignalCompressorBand> &
PhSignalMultibandCompressorNode::bands() const {
  return _impl->bands;
}
void PhSignalMultibandCompressorNode::setBands(
    const std::vector<PhSignalCompressorBand> &given) {
  std::vector<PhSignalCompressorBand> bands = given;
  // Without any it would be no compressor: one, for all of the sound.
  bands.resize(std::clamp<size_t>(bands.size(), 1, kMostBands));
  const auto hold = [](float &value, float least, float most, float otherwise) {
    value = std::isfinite(value) ? std::clamp(value, least, most) : otherwise;
  };
  const PhSignalCompressorBand usual;
  for (PhSignalCompressorBand &band : bands) {
    hold(band.upTo, 10.0f, 24000.0f, usual.upTo);
    hold(band.threshold, -80.0f, 0.0f, usual.threshold);
    hold(band.ratio, 1.0f, 100.0f, usual.ratio);
    hold(band.attack, 0.0f, 1.0f, usual.attack);
    hold(band.release, 0.001f, 5.0f, usual.release);
    hold(band.makeup, -24.0f, 48.0f, usual.makeup);
  }
  if (_impl->bands == bands)
    return;
  _impl->bands = std::move(bands);
  _impl->publish();
  notifyPropertyChanged("bands");
}

float PhSignalMultibandCompressorNode::knee() const { return _impl->knee; }
void PhSignalMultibandCompressorNode::setKnee(float decibels) {
  if (!std::isfinite(decibels))
    return;
  decibels = std::clamp(decibels, 0.0f, 40.0f);
  if (_impl->knee == decibels)
    return;
  _impl->knee = decibels;
  _impl->publish();
  notifyPropertyChanged("knee");
}

int PhSignalMultibandCompressorNode::solo() const { return _impl->solo; }
void PhSignalMultibandCompressorNode::setSolo(int band) {
  band = std::clamp(band, 0, static_cast<int>(kMostBands));
  if (_impl->solo == band)
    return;
  _impl->solo = band;
  _impl->publish();
  notifyPropertyChanged("solo");
}

std::unique_ptr<PhAudioProcessor>
PhSignalMultibandCompressorNode::createProcessor(
    const PhAudioProcessSetup &) const {
  return std::make_unique<MultibandCompressorProcessor>(
      static_cast<int>(_impl->bands.size()));
}

std::shared_ptr<const PhAudioParameters>
PhSignalMultibandCompressorNode::parameters() const {
  return _impl->parameters;
}

// Into how many parts it is taken is what rebuilds.
uint64_t PhSignalMultibandCompressorNode::processorSignature() const {
  return _impl->bands.size();
}

PH_REGISTRATION {
  PhType<PhSignalCrossoverNode>("SignalCrossoverNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Takes a sound apart into what is below a frequency and what "
                "is above it. Added up again they are as loud as it was.")
      .property("frequency", &PhSignalCrossoverNode::frequency,
                &PhSignalCrossoverNode::setFrequency)
      .meta(PhMeta::Description, "Where the one ends and the other begins.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 10.0)
      .meta(PhMeta::Max, 24000.0)
      .meta(PhMeta::Step, 10.0);

  PhType<PhSignalCompressorBand>("CompressorBand")
      .module("Graph")
      .constructor<>()
      .property("upTo", &PhSignalCompressorBand::upTo)
      .meta(PhMeta::Description,
            "The frequency it goes up to, from where the one before it ends. "
            "The last goes to the end, whatever is here.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 10.0)
      .meta(PhMeta::Max, 24000.0)
      .meta(PhMeta::Step, 10.0)
      .property("threshold", &PhSignalCompressorBand::threshold)
      .meta(PhMeta::Description, "From how loud on it is turned down.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -80.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Step, 0.5)
      .property("ratio", &PhSignalCompressorBand::ratio)
      .meta(PhMeta::Description,
            "How many decibels past the threshold are left as one. 1 leaves "
            "it as it is.")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 100.0)
      .meta(PhMeta::Step, 0.5)
      .property("attack", &PhSignalCompressorBand::attack)
      .meta(PhMeta::Description, "How long it takes to turn down.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.001)
      .property("release", &PhSignalCompressorBand::release)
      .meta(PhMeta::Description, "How long it takes to come back.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Step, 0.01)
      .property("makeup", &PhSignalCompressorBand::makeup)
      .meta(PhMeta::Description, "How much all of it is raised afterwards.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -24.0)
      .meta(PhMeta::Max, 48.0)
      .meta(PhMeta::Step, 0.5);

  PhType<PhSignalMultibandCompressorNode>("SignalMultibandCompressorNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A compressor for each part of a sound, so that what is loud "
                "in one does not turn down the others.")
      .property("bands", &PhSignalMultibandCompressorNode::bands,
                &PhSignalMultibandCompressorNode::setBands)
      .meta(PhMeta::Description,
            "The parts it is taken into, the lowest first: 1 to 6.")
      .property("knee", &PhSignalMultibandCompressorNode::knee,
                &PhSignalMultibandCompressorNode::setKnee)
      .meta(PhMeta::Description,
            "Over how wide a range around the threshold it sets in.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 40.0)
      .meta(PhMeta::Step, 1.0)
      .property("solo", &PhSignalMultibandCompressorNode::solo,
                &PhSignalMultibandCompressorNode::setSolo)
      .meta(PhMeta::Description,
            "The part that is heard alone, from 1, to set it by; 0 is all.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 6)
      .meta(PhMeta::Step, 1);
}
