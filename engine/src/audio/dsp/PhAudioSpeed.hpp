#pragma once

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioStretch.hpp"

#include <cstdint>

// A recording at another speed: at the pitch it was recorded at, or as a tape
// that runs faster. For what plays sound outside a patch, interleaved.
//
// Realtime-safe once prepared. Forwards only.
class PhAudioSpeed {
private:
  PhAudioStretch _stretch;
  bool _keepsPitch = true;
  double _moved = 1.0; // a frame, before now

public:
  // How far past the place it is at it reads, in frames of the recording, at
  // `moves` a frame; and how far before it.
  static constexpr double ahead(double moves) {
    return (1.0 + moves) * PhAudioStretch::kSize / 2;
  }
  static constexpr double behind(double moves) {
    constexpr double kHop =
        static_cast<double>(PhAudioStretch::kSize) / PhAudioStretch::kOverlap;
    constexpr double kHalf = PhAudioStretch::kSize / 2.0;
    return moves * (kHalf - kHop) + kHalf + kHop;
  }

  void prepare(int channels) { _stretch.prepare(channels); }
  // The next frame goes on from the recording as it is, or from nothing.
  void reset() {
    _stretch.reset();
    _moved = 1.0;
  }

  // `frames` of it, the first at `place`, each `moves` further. `at(channel,
  // frame)` is a sample, 0 where there is none.
  template <typename At>
  void read(const At &at, double place, double moves, bool keepsPitch,
            float *out, int frames) {
    const int channels = _stretch.channels();
    if (keepsPitch != _keepsPitch) {
      _keepsPitch = keepsPitch;
      _stretch.reset();
    }
    const auto sample = [&](int channel, double where) {
      return phBetweenSamples([&](int64_t frame) { return at(channel, frame); },
                              where);
    };
    for (int f = 0; f < frames; ++f, out += channels) {
      const double here = place + moves * f;
      if (!keepsPitch) {
        for (int c = 0; c < channels; ++c)
          out[c] = sample(c, here);
        continue;
      }
      // Where it was, at the speed it had: from there it is taken up in step.
      _stretch.advance(
          [&](int ahead) {
            return here + (ahead < 0 ? _moved : moves) * ahead;
          },
          sample, 1.0);
      for (int c = 0; c < channels; ++c)
        out[c] = _stretch.sample(c);
      _stretch.next();
    }
    _moved = moves;
  }
};
