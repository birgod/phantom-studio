#include "audio/PhVoiceDetector.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr int kRate = 16000;
constexpr size_t kFrame = 320; // 20 ms

// Above the floor by this much is certainly speech; by less than the low end,
// certainly not. In between, a ramp -- 0.5 lands at 12 dB.
constexpr double kQuietDb = 6;
constexpr double kSpeechDb = 18;
// Anything quieter than this is silence, whatever the floor says.
constexpr double kSilenceDb = -60;
// The floor drops at once and rises slowly (2.5 dB/s), so a long sentence
// does not lift it to its own level.
constexpr double kRisePerFrame = 0.05;

class PhEnergyVoiceDetector : public PhVoiceDetector {
public:
  int sampleRate() const override { return kRate; }
  size_t frameSize() const override { return kFrame; }

  void process(const float *samples, size_t frames,
               std::vector<float> &probabilities) override {
    for (size_t f = 0; f < frames; ++f) {
      double power = 0;
      for (size_t i = 0; i < kFrame; ++i) {
        const double s = samples[f * kFrame + i];
        power += s * s;
      }
      const double db = 10 * std::log10(power / kFrame + 1e-12);
      if (!_started || db < _floor) {
        _floor = db;
        _started = true;
      } else {
        _floor += std::min(db - _floor, kRisePerFrame);
      }
      const double above = db - _floor;
      const double p =
          db < kSilenceDb
              ? 0.0
              : std::clamp((above - kQuietDb) / (kSpeechDb - kQuietDb), 0.0,
                           1.0);
      probabilities.push_back(static_cast<float>(p));
    }
  }

  void reset() override { _started = false; }

private:
  bool _started = false;
  double _floor = 0;
};
} // namespace

std::unique_ptr<PhVoiceDetector> phCreateEnergyVoiceDetector() {
  return std::make_unique<PhEnergyVoiceDetector>();
}
