#include "graph/nodes/signal/PhSignalShiftNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioOverlap.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace {

constexpr float kRound = 2.0f * std::numbers::pi_v<float>;
constexpr int kOverlap = 8;

// Each peak of the spectrum is a tone, with what is around it as far as the
// valleys on both sides. It is moved as a whole to where the tone is to be, and
// turned by as much as the tone there gets ahead of the one here in a hop, so
// that one spectrum goes on from the other (Laroche and Dolson).
class PitchShiftProcessor : public PhAudioProcessor {
private:
  struct Bin {
    float loud = 0.0f;
    float phase = 0.0f;
    float turned = 0.0f; // by how much it was
    float turn = 0.0f;
  };

  int _size;
  int _sampleRate = 48000;
  PhAudioOverlap _spectra;
  int _channels = 0;
  std::vector<Bin> _bins; // of all the channels together
  std::vector<const float *> _input;

  void shift(const float *const *in, float *const *out, float ratio) {
    const int bins = _spectra.bins();
    const auto bin = [&](int k) -> Bin & {
      return _bins[static_cast<size_t>(k)];
    };
    // The channels move as one, or what is in the middle would wander.
    int loudest = 0;
    float most = -1.0f;
    for (int c = 0; c < _channels; ++c) {
      float power = 0.0f;
      for (int k = 0; k < bins; ++k)
        power +=
            in[c * 2][k] * in[c * 2][k] + in[c * 2 + 1][k] * in[c * 2 + 1][k];
      if (power > most) {
        most = power;
        loudest = c;
      }
    }
    for (int k = 0; k < bins; ++k) {
      float power = 0.0f;
      for (int c = 0; c < _channels; ++c)
        power +=
            in[c * 2][k] * in[c * 2][k] + in[c * 2 + 1][k] * in[c * 2 + 1][k];
      bin(k).loud = power;
      bin(k).turned = bin(k).turn;
    }

    const float perBin = kRound * static_cast<float>(_spectra.hop()) /
                         static_cast<float>(_size); // radians a hop
    const auto isPeak = [&](int k) {
      const float here = bin(k).loud;
      for (int aside = 1; aside <= 2; ++aside)
        if ((k >= aside && bin(k - aside).loud > here) ||
            (k + aside < bins && bin(k + aside).loud >= here))
          return false;
      return here > 0.0f;
    };
    int begin = 0;
    int peak = 0;
    while (peak < bins && !isPeak(peak))
      ++peak;
    while (peak < bins) {
      int next = peak + 1;
      while (next < bins && !isPeak(next))
        ++next;
      int end = bins;
      if (next < bins) {
        end = peak + 1;
        for (int k = peak + 1; k < next; ++k)
          if (bin(k).loud < bin(end).loud)
            end = k;
      }

      // The tone is where its phase says, which has gone on since the last.
      const float phase =
          std::atan2(in[loudest * 2 + 1][peak], in[loudest * 2][peak]);
      const float aside = std::remainder(
          phase - bin(peak).phase - perBin * static_cast<float>(peak), kRound);
      const float tone = static_cast<float>(peak) + aside / perBin; // in bins
      const float further = tone * (ratio - 1.0f);
      const float turn =
          std::remainder(bin(peak).turned + further * perBin, kRound);
      const int by = static_cast<int>(std::lround(further));
      const float x = std::cos(turn);
      const float y = std::sin(turn);
      for (int k = begin; k < end; ++k) {
        bin(k).turn = turn;
        const int to = k + by;
        if (to < 0 || to >= bins)
          continue;
        for (int c = 0; c < _channels; ++c) {
          const float real = in[c * 2][k];
          const float imaginary = in[c * 2 + 1][k];
          out[c * 2][to] += real * x - imaginary * y;
          out[c * 2 + 1][to] += real * y + imaginary * x;
        }
      }
      begin = end;
      peak = next;
    }
    for (int k = 0; k < bins; ++k)
      bin(k).phase = std::atan2(in[loudest * 2 + 1][k], in[loudest * 2][k]);
  }

public:
  explicit PitchShiftProcessor(int size) : _size(size) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _channels = std::max(0, setup.outputChannels);
    _spectra.prepare(_size, kOverlap, _channels, _channels);
    _bins.assign(static_cast<size_t>(_spectra.bins()), {});
    _input.assign(static_cast<size_t>(_channels), nullptr);
  }
  void reset() override { _spectra.reset(); }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<PitchShiftProcessor *>(&previous);
    if (!from || from->_size != _size || from->_channels != _channels)
      return;
    _spectra.takeOver(from->_spectra);
    _bins.swap(from->_bins);
  }

  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels != _channels)
      return;
    for (int c = 0; c < _channels; ++c)
      _input[static_cast<size_t>(c)] =
          phPinChannel(block, block.inputPort(0), c);
    const float *by = phPinChannel(block, block.inputPort(1), 0);
    float semitones = phParameter(block, 0);
    if (by && std::isfinite(by[0]))
      semitones += by[0];
    const float ratio = std::exp2(std::clamp(semitones, -48.0f, 48.0f) / 12.0f);
    _spectra.process(_input.data(), block.output, block.frames,
                     [&](const float *const *in, float *const *out) {
                       shift(in, out, ratio);
                     });
  }
};

// Two copies of the sound, a quarter of a round apart at every frequency there
// is to hear, make one that turns; turning it more or less moves all of it.
class FrequencyShiftProcessor : public PhAudioProcessor {
private:
  // Olli Niemitalo's pair of all-passes.
  static constexpr std::array<double, 4> kFirst = {
      0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737};
  static constexpr std::array<double, 4> kSecond = {
      0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278};

  struct Pass {
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    double next(double x, double a) {
      const double y = a * a * (x + y2) - x2;
      x2 = x1;
      x1 = x;
      y2 = y1;
      y1 = y;
      return y;
    }
  };
  struct Channel {
    std::array<Pass, 4> first;
    std::array<Pass, 4> second;
    double late = 0.0;
  };

  std::vector<Channel> _state;
  double _turn = 0.0; // of a round
  PhAudioGlide _shift;
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _state.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), {});
    _shift.prepare(0.01, _sampleRate);
  }
  void reset() override { std::ranges::fill(_state, Channel{}); }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<FrequencyShiftProcessor *>(&previous);
    if (!from || from->_state.size() != _state.size())
      return;
    _state.swap(from->_state);
    _turn = from->_turn;
    _shift.takeOver(from->_shift);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const float *by = phPinChannel(block, block.inputPort(1), 0);
    _shift.setTarget(phParameter(block, 0));
    const int channels =
        std::min(block.outputChannels, static_cast<int>(_state.size()));
    for (int f = 0; f < block.frames; ++f) {
      double hertz = _shift.next();
      if (by && std::isfinite(by[f]))
        hertz += by[f];
      _turn += hertz / _sampleRate;
      _turn -= std::floor(_turn);
      const double x = std::cos(2.0 * std::numbers::pi * _turn);
      const double y = std::sin(2.0 * std::numbers::pi * _turn);
      for (int c = 0; c < channels; ++c) {
        Channel &state = _state[static_cast<size_t>(c)];
        const float *input = phPinChannel(block, in, c);
        const double sound = input && std::isfinite(input[f]) ? input[f] : 0.0;
        double real = sound;
        double quarter = sound;
        for (size_t i = 0; i < kFirst.size(); ++i) {
          real = state.first[i].next(real, kFirst[i]);
          quarter = state.second[i].next(quarter, kSecond[i]);
        }
        const double late = std::exchange(state.late, real);
        block.output[c][f] = static_cast<float>(late * x + quarter * y);
      }
    }
  }
};

} // namespace

PhSignalPitchShiftNode::PhSignalPitchShiftNode()
    : PhSignalSettingsNode("Pitch Shift", {0.0f}) {
  addSignalInput("in");
  addSignalInput("modulation");
  addSignalOutput("out");
}

void PhSignalPitchShiftNode::setSize(int frames) {
  frames = static_cast<int>(
      std::bit_ceil(static_cast<unsigned>(std::clamp(frames, 256, 16384))));
  if (_size == frames)
    return;
  _size = frames;
  notifyPropertyChanged("size");
}

void PhSignalPitchShiftNode::setCompensate(bool compensate) {
  if (_compensate == compensate)
    return;
  _compensate = compensate;
  notifyPropertyChanged("compensate");
}

uint64_t PhSignalPitchShiftNode::processorSignature() const {
  return static_cast<uint64_t>(_size) * 2 + (_compensate ? 1 : 0);
}

std::unique_ptr<PhAudioProcessor>
PhSignalPitchShiftNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<PitchShiftProcessor>(_size);
}

PhSignalFrequencyShiftNode::PhSignalFrequencyShiftNode()
    : PhSignalSettingsNode("Frequency Shift", {0.0f}) {
  addSignalInput("in");
  addSignalInput("modulation");
  addSignalOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhSignalFrequencyShiftNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<FrequencyShiftProcessor>();
}

PH_REGISTRATION {
  PhType<PhSignalPitchShiftNode>("SignalPitchShiftNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "The same sound higher or lower, as fast as it was. What comes "
                "in at modulation is added to the pitch, in semitones.")
      .property("pitch", &PhSignalPitchShiftNode::pitch,
                &PhSignalPitchShiftNode::setPitch)
      .meta(PhMeta::Description, "How much higher: 12 is an octave.")
      .meta(PhMeta::Unit, "semitones")
      .meta(PhMeta::Min, -48.0)
      .meta(PhMeta::Max, 48.0)
      .meta(PhMeta::Step, 0.1)
      .property("size", &PhSignalPitchShiftNode::size,
                &PhSignalPitchShiftNode::setSize)
      .meta(PhMeta::Min, 256)
      .meta(PhMeta::Max, 16384)
      .meta(PhMeta::Description,
            "How many frames of the sound it looks at, a power of two. More "
            "are better for low notes and chords, fewer for drums and speech; "
            "what comes out is late by as many.")
      .property("compensate", &PhSignalPitchShiftNode::isCompensated,
                &PhSignalPitchShiftNode::setCompensate)
      .meta(PhMeta::Description,
            "Whether what is wired around it waits for it, so that both are "
            "heard at once. Off, the rest of the patch is as quick as it can "
            "be, which is for singing or playing along with it.");

  PhType<PhSignalFrequencyShiftNode>("SignalFrequencyShiftNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Moves every frequency in a sound by as many hertz, which "
                "leaves it out of tune with itself: bells and robots, or a "
                "slow drift. What comes in at modulation is added, in hertz.")
      .property("shift", &PhSignalFrequencyShiftNode::shift,
                &PhSignalFrequencyShiftNode::setShift)
      .meta(PhMeta::Description, "How far up; below 0 it goes down.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, -20000.0)
      .meta(PhMeta::Max, 20000.0);
}
