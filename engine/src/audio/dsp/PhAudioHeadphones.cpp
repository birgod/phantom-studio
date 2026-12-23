#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioSpatializer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

// A head and two ears worked out rather than measured: C. P. Brown and R. O.
// Duda, "A structural model for binaural sound synthesis", IEEE Transactions on
// Speech and Audio Processing 6(5), 1998. The head is a ball, which one ear
// hears around later and duller than the other; the folds of the ear add
// echoes that depend on how high a sound is, and on whether it is behind.

namespace {

constexpr double kPi = std::numbers::pi_v<double>;
constexpr double kHeadRadius = 0.0875; // metres
constexpr double kSpeedOfSound = 343.0;
constexpr double kAcross = kHeadRadius / kSpeedOfSound; // seconds

// The echoes of the ear: how strong, and how late in samples at 44100 Hz.
struct Echo {
  double strength;
  double swing;
  double late;
  double turns;
};
constexpr std::array<Echo, 5> kEchoes{{{0.5, 1.0, 2.0, 1.0},
                                       {-1.0, 5.0, 4.0, 0.5},
                                       {0.5, 5.0, 7.0, 0.5},
                                       {-0.25, 5.0, 11.0, 0.5},
                                       {0.25, 5.0, 13.0, 0.5}}};
constexpr double kEchoRate = 44100.0;

class HeadphoneSourceProcessor : public PhAudioProcessor {
private:
  struct Ear {
    // The sound itself, then the echoes; in samples.
    std::array<PhAudioGlide, kEchoes.size() + 1> delays;
    PhAudioGlide bright; // how much of the treble gets to it
    double x = 0.0;
    double y = 0.0;
  };
  std::array<Ear, 2> _ears;
  PhAudioGlide _gain;
  std::vector<float> _line; // a power of two long
  size_t _at = 0;
  int _sampleRate = 48000;

  // `incidence` is the angle between where the sound is and where the ear
  // points; `side` how far to the side it is, and `polar` how far around the
  // line through the ears, from ahead over the top to behind.
  void aim(Ear &ear, double incidence, double side, double polar) {
    const double around =
        incidence < kPi / 2.0 ? -std::cos(incidence) : incidence - kPi / 2.0;
    const double direct = kAcross * (1.0 + around) * _sampleRate;
    ear.delays[0].setTarget(direct);
    for (size_t i = 0; i < kEchoes.size(); ++i) {
      const Echo &echo = kEchoes[i];
      const double late =
          echo.late + echo.swing * std::cos(side / 2.0) *
                          std::sin(echo.turns * (kPi / 2.0 - polar));
      ear.delays[i + 1].setTarget(direct + std::max(0.0, late) * _sampleRate /
                                               kEchoRate);
    }
    // Brightest facing it, dullest a little before the far side: what goes
    // around both ways meets there.
    constexpr double kLeast = 0.1;
    constexpr double kDullest = 150.0 / 180.0;
    ear.bright.setTarget(1.0 + kLeast / 2.0 +
                         (1.0 - kLeast / 2.0) * std::cos(incidence / kDullest));
  }

  double read(double delay) const {
    const auto whole = static_cast<size_t>(delay);
    const double part = delay - static_cast<double>(whole);
    const size_t mask = _line.size() - 1;
    const double a = _line[(_at - whole) & mask];
    const double b = _line[(_at - whole - 1) & mask];
    return a + (b - a) * part;
  }

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    const double longest = kAcross * (1.0 + kPi / 2.0) * _sampleRate +
                           18.0 * _sampleRate / kEchoRate + 2.0;
    size_t size = 16;
    while (static_cast<double>(size) < longest + 2.0)
      size *= 2;
    _line.assign(size, 0.0f);
    _at = 0;
    for (Ear &ear : _ears) {
      ear = {};
      for (PhAudioGlide &delay : ear.delays)
        delay.prepare(0.02, _sampleRate);
      ear.bright.prepare(0.02, _sampleRate);
    }
    _gain.prepare(0.01, _sampleRate);
  }

  void reset() override {
    std::ranges::fill(_line, 0.0f);
    for (Ear &ear : _ears)
      ear.x = ear.y = 0.0;
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<HeadphoneSourceProcessor *>(&previous);
    if (!from || from->_line.size() != _line.size())
      return;
    _line.swap(from->_line);
    _at = from->_at;
    _ears = from->_ears;
    _gain.takeOver(from->_gain);
  }

  void process(const PhAudioProcessBlock &block) override {
    const double azimuth = phParameter(block, PhSpatialParamAzimuth);
    const double elevation = phParameter(block, PhSpatialParamElevation);
    _gain.setTarget(phParameter(block, PhSpatialParamGain) /
                    std::max(1.0f, phParameter(block, PhSpatialParamDistance)) *
                    std::numbers::sqrt2 /
                    2.0); // as loud ahead as between two speakers

    const double right = std::sin(azimuth) * std::cos(elevation);
    const double ahead = std::cos(azimuth) * std::cos(elevation);
    const double up = std::sin(elevation);
    const double side = std::asin(std::clamp(right, -1.0, 1.0));
    double polar = std::atan2(up, ahead);
    if (polar < -kPi / 2.0)
      polar += 2.0 * kPi;
    aim(_ears[0], kPi / 2.0 + side, side, polar);
    aim(_ears[1], kPi / 2.0 - side, side, polar);

    // One pole and one zero, for the shadow of the head.
    const double pole = 2.0 * kSpeedOfSound / kHeadRadius;
    const double rate = 2.0 * _sampleRate;
    const double scale = 1.0 / (rate + pole);

    const size_t mask = _line.size() - 1;
    for (int f = 0; f < block.frames; ++f) {
      double sample = 0.0;
      for (int c = 0; c < block.inputChannels; ++c)
        sample += block.input[c][f];
      if (block.inputChannels > 1)
        sample /= block.inputChannels;
      _at = (_at + 1) & mask;
      _line[_at] = static_cast<float>(sample * _gain.next());

      std::array<double, 2> heard{};
      for (size_t e = 0; e < 2; ++e) {
        Ear &ear = _ears[e];
        double x = read(ear.delays[0].next());
        for (size_t i = 0; i < kEchoes.size(); ++i)
          x += kEchoes[i].strength * read(ear.delays[i + 1].next());
        const double treble = ear.bright.next() * rate;
        ear.y = ((treble + pole) * x + (pole - treble) * ear.x -
                 (pole - rate) * ear.y) *
                scale;
        ear.x = x;
        heard[e] = ear.y;
      }
      if (block.outputChannels == 1) {
        block.output[0][f] = static_cast<float>((heard[0] + heard[1]) / 2.0);
      } else if (block.outputChannels > 1) {
        block.output[0][f] = static_cast<float>(heard[0]);
        block.output[1][f] = static_cast<float>(heard[1]);
      }
    }
    for (int c = 2; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

class HeadphoneSpatializer : public PhAudioSpatializer {
public:
  std::string name() const override { return "headphones"; }
  std::string displayName() const override { return "Headphones"; }

  std::unique_ptr<PhAudioProcessor>
  createSourceProcessor(const PhAudioSpeakerLayout &) override {
    return std::make_unique<HeadphoneSourceProcessor>();
  }
};

} // namespace

std::unique_ptr<PhAudioSpatializer> phCreateHeadphoneSpatializer() {
  return std::make_unique<HeadphoneSpatializer>();
}
