#include "audio/dsp/PhAudioSpatializer.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr double kPi = std::numbers::pi_v<double>;

// Shortest way round the circle, so a source at 359 degrees is next to one at
// 1 degree rather than most of a turn away.
float angleBetween(float a, float b) {
  float diff = std::fmod(a - b + static_cast<float>(kPi), 2.0f * kPi);
  if (diff < 0.0f)
    diff += 2.0f * static_cast<float>(kPi);
  return std::abs(diff - static_cast<float>(kPi));
}

class PanningSourceProcessor : public PhAudioProcessor {
private:
  PhAudioSpeakerLayout _layout;
  std::vector<float> _gains;   // per speaker, where the ramp is heading
  std::vector<float> _current; // per speaker, where it is
  float _step = 0.0f;

  // Fill _gains for a direction and distance.
  void computeGains(float azimuth, float distance, float gain) {
    const int speakers = _layout.channels();

    // Inverse distance, with a metre of headroom so a source arriving at the
    // listener does not divide by zero and take the roof off.
    const float attenuation = gain / std::max(1.0f, distance);

    if (speakers <= 1) {
      _gains[0] = attenuation;
      return;
    }

    // The two speakers either side of the direction, weighted by how close
    // each is. Constant power, so a source crossing between them does not dip
    // in the middle -- amplitude panning would, and the dip is audible as a
    // hole in the middle of the rig.
    int nearest = 0, second = 1;
    float nearestAngle = angleBetween(azimuth, _layout.azimuths[0]);
    float secondAngle = angleBetween(azimuth, _layout.azimuths[1]);
    if (secondAngle < nearestAngle) {
      std::swap(nearest, second);
      std::swap(nearestAngle, secondAngle);
    }
    for (int i = 2; i < speakers; ++i) {
      const float angle = angleBetween(azimuth, _layout.azimuths[i]);
      if (angle < nearestAngle) {
        second = nearest;
        secondAngle = nearestAngle;
        nearest = i;
        nearestAngle = angle;
      } else if (angle < secondAngle) {
        second = i;
        secondAngle = angle;
      }
    }

    std::fill(_gains.begin(), _gains.end(), 0.0f);
    const float span = nearestAngle + secondAngle;
    const float t = span > 0.0f ? nearestAngle / span : 0.0f;
    _gains[nearest] =
        attenuation * std::cos(t * 0.5f * static_cast<float>(kPi));
    _gains[second] = attenuation * std::sin(t * 0.5f * static_cast<float>(kPi));
  }

public:
  explicit PanningSourceProcessor(PhAudioSpeakerLayout layout)
      : _layout(std::move(layout)) {
    const size_t speakers =
        static_cast<size_t>(std::max(1, _layout.channels()));
    _gains.assign(speakers, 0.0f);
    _current.assign(speakers, 0.0f);
  }

  void prepare(const PhAudioProcessSetup &setup) override {
    // Same ~5ms as a fader. A source that jumps between speakers clicks in
    // exactly the same way a gain that jumps does.
    _step = static_cast<float>(1.0 / (0.005 * std::max(1, setup.sampleRate)));
    std::fill(_current.begin(), _current.end(), 0.0f);
  }

  void reset() override { std::fill(_current.begin(), _current.end(), 0.0f); }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<PanningSourceProcessor *>(&previous);
        from && from->_current.size() == _current.size())
      _current.swap(from->_current);
  }

  void process(const PhAudioProcessBlock &block) override {
    const float azimuth =
        block.params ? block.params[PhSpatialParamAzimuth] : 0.0f;
    const float distance =
        block.params ? block.params[PhSpatialParamDistance] : 1.0f;
    const float gain = block.params ? block.params[PhSpatialParamGain] : 1.0f;
    computeGains(azimuth, distance, gain);

    const int speakers =
        std::min(block.outputChannels, static_cast<int>(_gains.size()));

    for (int c = 0; c < speakers; ++c) {
      float value = _current[c];
      const float target = _gains[c];
      for (int f = 0; f < block.frames; ++f) {
        if (value < target)
          value = std::min(target, value + _step);
        else if (value > target)
          value = std::max(target, value - _step);
        // One channel in: a source is a sound, not a stereo image. Anything
        // wider is summed down first rather than half-ignored.
        float sample = 0.0f;
        for (int ic = 0; ic < block.inputChannels; ++ic)
          sample += block.input[ic][f];
        if (block.inputChannels > 1)
          sample /= static_cast<float>(block.inputChannels);
        block.output[c][f] = sample * value;
      }
      _current[c] = value;
    }
    for (int c = speakers; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

class PanningSpatializer : public PhAudioSpatializer {
public:
  std::string name() const override { return "panning"; }
  std::string displayName() const override { return "Amplitude panning"; }

  std::unique_ptr<PhAudioProcessor>
  createSourceProcessor(const PhAudioSpeakerLayout &layout) override {
    return std::make_unique<PanningSourceProcessor>(layout);
  }
};

} // namespace

PhAudioSpeakerLayout phDefaultSpeakerLayout(int channels) {
  PhAudioSpeakerLayout layout;
  if (channels <= 1) {
    layout.azimuths = {0.0f};
    return layout;
  }
  if (channels == 2) {
    // The conventional pair, thirty degrees either side.
    const float thirty = static_cast<float>(kPi) / 6.0f;
    layout.azimuths = {-thirty, thirty};
    return layout;
  }
  layout.azimuths.reserve(static_cast<size_t>(channels));
  for (int i = 0; i < channels; ++i)
    layout.azimuths.push_back(static_cast<float>(2.0 * kPi * i / channels));
  return layout;
}

std::unique_ptr<PhAudioSpatializer> phCreatePanningSpatializer() {
  return std::make_unique<PanningSpatializer>();
}
