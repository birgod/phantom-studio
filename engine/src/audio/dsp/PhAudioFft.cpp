#include "audio/dsp/PhAudioFft.hpp"

#include <algorithm>
#include <bit>
#include <vector>

#include <unsupported/Eigen/FFT>

struct PhAudioFft::Impl {
  Eigen::FFT<float> fft;
  int size;

  explicit Impl(int wanted)
      : size(static_cast<int>(std::bit_ceil(
            static_cast<unsigned>(std::clamp(wanted, 16, 65536))))) {
    fft.SetFlag(Eigen::FFT<float>::HalfSpectrum);
  }
};

PhAudioFft::PhAudioFft(int size) : _impl(std::make_unique<Impl>(size)) {
  // It makes its tables the first time it is used for a length.
  std::vector<float> sound(static_cast<size_t>(_impl->size), 0.0f);
  std::vector<std::complex<float>> turned(static_cast<size_t>(bins()));
  forward(sound.data(), turned.data());
  inverse(turned.data(), sound.data());
}

PhAudioFft::~PhAudioFft() = default;

int PhAudioFft::size() const { return _impl->size; }

void PhAudioFft::forward(const float *sound, std::complex<float> *bins) {
  _impl->fft.fwd(bins, sound, _impl->size);
}

void PhAudioFft::inverse(const std::complex<float> *bins, float *sound) {
  _impl->fft.inv(sound, bins, _impl->size);
}
