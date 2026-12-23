#include "audio/dsp/PhAudioStretch.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

void PhAudioStretch::prepare(int channels, int size) {
  _channels = std::max(channels, 0);
  _fft = std::make_unique<PhAudioFft>(size);
  _size = _fft->size();
  _hop = _size / kOverlap;
  const auto count = static_cast<size_t>(_size);
  _window.resize(count);
  // Hann, twice over: as it is read and as it is laid down. Four overlap to 1.5
  // of it.
  for (int i = 0; i < _size; ++i)
    _window[static_cast<size_t>(i)] =
        (0.5f -
         0.5f * std::cos(2.0f * std::numbers::pi_v<float> *
                         static_cast<float>(i) / static_cast<float>(_size))) *
        std::sqrt(2.0f / 3.0f);
  _piece.assign(count, 0.0f);
  _made.assign(count * static_cast<size_t>(_channels), 0.0f);
  const size_t bins =
      static_cast<size_t>(_fft->bins()) * static_cast<size_t>(_channels);
  for (auto *each : {&_now, &_before, &_last})
    each->assign(bins, {});
  _loud.assign(static_cast<size_t>(_fft->bins()), 0.0f);
  _begun = false;
  _at = 0;
}

void PhAudioStretch::reset() {
  std::ranges::fill(_made, 0.0f);
  _begun = false;
  _at = 0;
}

void PhAudioStretch::takeOver(PhAudioStretch &previous) {
  if (previous._size != _size || previous._channels != _channels)
    return;
  _made.swap(previous._made);
  _last.swap(previous._last);
  _begun = previous._begun;
  _at = previous._at;
}

void PhAudioStretch::take(bool earlier, int channel) {
  for (size_t i = 0; i < _piece.size(); ++i)
    _piece[i] *= _window[i];
  _fft->forward(_piece.data(),
                (earlier ? _before : _now).data() + channel * _fft->bins());
}

// The hop that was given goes, and there is room for the next.
void PhAudioStretch::onward() {
  for (int c = 0; c < _channels; ++c) {
    float *made = _made.data() + c * _size;
    std::copy(made + _hop, made + _size, made);
    std::fill(made + _size - _hop, made + _size, 0.0f);
  }
}

void PhAudioStretch::lay() {
  const int bins = _fft->bins();
  // The channels are turned as one, or what is in the middle would wander.
  float rise = 0.0f;
  float whole = 0.0f;
  for (int k = 0; k < bins; ++k) {
    float now = 0.0f;
    float before = 0.0f;
    for (int c = 0; c < _channels; ++c) {
      now += std::norm(_now[static_cast<size_t>(c * bins + k)]);
      before += std::norm(_before[static_cast<size_t>(c * bins + k)]);
    }
    _loud[static_cast<size_t>(k)] = now;
    // The higher ones say more: a blow has them and a tone hardly.
    const float more = std::sqrt(now) * static_cast<float>(k);
    rise += std::max(0.0f, more - std::sqrt(before) * static_cast<float>(k));
    whole += more;
  }
  const bool struck = rise > whole * 0.55f;
  if (_begun && !struck) {
    const auto isPeak = [&](int k) {
      const float here = _loud[static_cast<size_t>(k)];
      for (int aside = 1; aside <= 2; ++aside)
        if ((k >= aside && _loud[static_cast<size_t>(k - aside)] > here) ||
            (k + aside < bins && _loud[static_cast<size_t>(k + aside)] >= here))
          return false;
      return here > 0.0f;
    };
    // Each tone with what is around it, as far as the valleys on both sides.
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
          if (_loud[static_cast<size_t>(k)] < _loud[static_cast<size_t>(end)])
            end = k;
      }
      // As far as the last piece was turned against what the recording was a
      // hop ago, which this one goes on from.
      std::complex<float> turn = 0.0f;
      for (int c = 0; c < _channels; ++c)
        turn += _last[static_cast<size_t>(c * bins + peak)] *
                std::conj(_before[static_cast<size_t>(c * bins + peak)]);
      const float length = std::abs(turn);
      if (length > 1e-20f) {
        turn /= length;
        for (int c = 0; c < _channels; ++c)
          for (int k = begin; k < end; ++k)
            _now[static_cast<size_t>(c * bins + k)] *= turn;
      }
      begin = end;
      peak = next;
    }
  }
  for (int c = 0; c < _channels; ++c) {
    _fft->inverse(_now.data() + c * bins, _piece.data());
    float *made = _made.data() + c * _size;
    for (size_t i = 0; i < _piece.size(); ++i)
      made[i] += _piece[i] * _window[i];
  }
  _last.swap(_now);
}
