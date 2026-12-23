#include "audio/dsp/PhAudioOverlap.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

void PhAudioOverlap::prepare(int size, int overlap, int inputs, int outputs) {
  _fft = std::make_unique<PhAudioFft>(size);
  _size = _fft->size();
  _hop = std::max(1, _size / std::max(2, overlap));

  // Going in and coming out it is faded the same way. Two that overlap by half
  // sum to one when each is the root of Hann's; more of them are smoother with
  // Hann's itself.
  _window.resize(static_cast<size_t>(_size));
  double sum = 0.0;
  double squares = 0.0;
  for (int i = 0; i < _size; ++i) {
    const double hann =
        0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / _size);
    const double value = _size / _hop < 3 ? std::sqrt(hann) : hann;
    _window[static_cast<size_t>(i)] = static_cast<float>(value);
    sum += value;
    squares += value * value;
  }
  _scale = static_cast<float>(2.0 / sum);
  _layered = static_cast<float>(_hop / squares) / _scale;

  const auto length = static_cast<size_t>(_size);
  const auto bins = static_cast<size_t>(this->bins());
  _heard.assign(static_cast<size_t>(inputs), std::vector<float>(length, 0.0f));
  _given.assign(static_cast<size_t>(outputs), std::vector<float>(length, 0.0f));
  _inPlanes.assign(static_cast<size_t>(inputs) * 2,
                   std::vector<float>(bins, 0.0f));
  _outPlanes.assign(static_cast<size_t>(outputs) * 2,
                    std::vector<float>(bins, 0.0f));
  _in.clear();
  for (const auto &plane : _inPlanes)
    _in.push_back(plane.data());
  _out.clear();
  for (auto &plane : _outPlanes)
    _out.push_back(plane.data());
  _sound.assign(length, 0.0f);
  _bins.assign(bins, {});
  _at = 0;
  _left = _hop;
}

void PhAudioOverlap::reset() {
  for (auto &ring : _heard)
    std::ranges::fill(ring, 0.0f);
  for (auto &ring : _given)
    std::ranges::fill(ring, 0.0f);
}

void PhAudioOverlap::takeOver(PhAudioOverlap &previous) {
  if (previous._size != _size || previous._hop != _hop)
    return;
  if (previous._heard.size() == _heard.size())
    _heard.swap(previous._heard);
  if (previous._given.size() == _given.size())
    _given.swap(previous._given);
  _at = previous._at;
  _left = previous._left;
}

int PhAudioOverlap::step(const float *const *input, float *const *output,
                         int from, int frames) {
  const int count = std::min({frames, _left, _size - _at});
  const auto at = static_cast<size_t>(_at);
  // All that comes in before any goes out: they may be the same memory.
  for (size_t c = 0; c < _heard.size(); ++c) {
    float *ring = _heard[c].data() + at;
    for (int f = 0; f < count; ++f) {
      const float x = input[c] ? input[c][from + f] : 0.0f;
      ring[f] = std::isfinite(x) ? x : 0.0f;
    }
  }
  for (size_t c = 0; c < _given.size(); ++c) {
    float *ring = _given[c].data() + at;
    std::copy_n(ring, count, output[c] + from);
    std::fill_n(ring, count, 0.0f);
  }
  _at = (_at + count) & (_size - 1);
  _left -= count;
  return count;
}

void PhAudioOverlap::takeApart() {
  const auto oldest = static_cast<size_t>(_at);
  const auto size = static_cast<size_t>(_size);
  for (size_t c = 0; c < _heard.size(); ++c) {
    for (size_t i = 0; i < size; ++i)
      _sound[i] = _heard[c][(oldest + i) & (size - 1)] * _window[i];
    _fft->forward(_sound.data(), _bins.data());
    for (size_t k = 0; k < _bins.size(); ++k) {
      _inPlanes[c * 2][k] = _bins[k].real() * _scale;
      _inPlanes[c * 2 + 1][k] = _bins[k].imag() * _scale;
    }
  }
  for (auto &plane : _outPlanes)
    std::ranges::fill(plane, 0.0f);
}

void PhAudioOverlap::putTogether() {
  const auto oldest = static_cast<size_t>(_at);
  const auto size = static_cast<size_t>(_size);
  for (size_t c = 0; c < _given.size(); ++c) {
    for (size_t k = 0; k < _bins.size(); ++k) {
      const float real = _outPlanes[c * 2][k];
      const float imaginary = _outPlanes[c * 2 + 1][k];
      _bins[k] = std::isfinite(real) && std::isfinite(imaginary)
                     ? std::complex(real, imaginary)
                     : std::complex<float>();
    }
    // What has no frequency, and what has the highest, has no phase either.
    _bins.front().imag(0.0f);
    _bins.back().imag(0.0f);
    _fft->inverse(_bins.data(), _sound.data());
    for (size_t i = 0; i < size; ++i)
      _given[c][(oldest + i) & (size - 1)] += _sound[i] * _window[i] * _layered;
  }
}
