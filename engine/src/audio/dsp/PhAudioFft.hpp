#pragma once

#include "reflection/PhApi.hpp"

#include <complex>
#include <cstddef>
#include <memory>

// The frequencies in a stretch of sound, and back: of one length, a power of
// two, with all it needs made beforehand. Realtime-safe once it is there.
class PH_API PhAudioFft {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // From 16 to 65536; another is the nearest there is above it.
  explicit PhAudioFft(int size);
  ~PhAudioFft();

  int size() const;
  // From nothing at all to half the sample rate, both of them included.
  int bins() const { return size() / 2 + 1; }

  // `sound` is size() long and `bins` bins(). The way back gives what went in.
  void forward(const float *sound, std::complex<float> *bins);
  void inverse(const std::complex<float> *bins, float *sound);
};
