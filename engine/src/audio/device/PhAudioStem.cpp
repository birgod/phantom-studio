#include "audio/device/PhAudioStem.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {
thread_local std::shared_ptr<PhAudioStem> tJoining;

// Frames the level is worked out for at once; between two it is a line.
constexpr int kStride = 64;
} // namespace

PhAudioStem::Joining::Joining(std::shared_ptr<PhAudioStem> stem)
    : _previous(std::exchange(tJoining, std::move(stem))) {}

PhAudioStem::Joining::~Joining() { tJoining = std::move(_previous); }

std::shared_ptr<PhAudioStem> PhAudioStem::joining() { return tJoining; }

void PhAudioStem::setFade(const Fade &fade) {
  if (fade == _told)
    return;
  _told = fade;
  _fades.publish(std::make_unique<Fade>(fade));
}

double PhAudioStem::level(double time) const {
  if (time >= _fade.open)
    return 1.0;
  if (time >= _fade.end)
    return 0.0;
  double level = 1.0;
  if (_fade.fadeIn > 0.0)
    level = std::clamp((time - _fade.begin) / _fade.fadeIn, 0.0, 1.0);
  if (_fade.fadeOut > 0.0)
    level = std::min(level, (_fade.end - time) / _fade.fadeOut);
  return level >= 1.0 ? 1.0 : std::sin(level * std::numbers::pi / 2.0);
}

void PhAudioStem::beginBlock(int64_t begin, int frames, int sampleRate) {
  if (const Fade *fade = _fades.acquire())
    _fade = *fade;
  _rate = std::max(sampleRate, 1);
  _begin = static_cast<double>(begin) / _rate;
  _frames = frames;
  _from = std::exchange(_to, _held ? 0.0f : 1.0f);

  // It rises once and falls once, so its ends say what is between them -- but
  // for one that opens again.
  const double end = _begin + static_cast<double>(frames) / _rate;
  _isOpen = _from == 1.0f && _to == 1.0f && level(_begin) >= 1.0 &&
            level(end) >= 1.0 && (_begin >= _fade.open || end <= _fade.end);
}

void PhAudioStem::apply(float *samples, int channels) const {
  // Held and let go over a moment, at the beginning of the block.
  const int turn = std::clamp(static_cast<int>(_rate * kCut), 1, _frames);
  const auto at = [&](int frame) {
    const float held =
        _from + (_to - _from) * std::min(1.0f, static_cast<float>(frame) /
                                                   static_cast<float>(turn));
    return held * static_cast<float>(
                      level(_begin + static_cast<double>(frame) / _rate));
  };
  float from = at(0);
  for (int begin = 0; begin < _frames; begin += kStride) {
    const int count = std::min(kStride, _frames - begin);
    const float to = at(begin + count);
    const float slope = (to - from) / static_cast<float>(count);
    float *out = samples + static_cast<size_t>(begin) * channels;
    for (int f = 0; f < count; ++f)
      for (int c = 0; c < channels; ++c)
        out[f * channels + c] *= from + slope * static_cast<float>(f);
    from = to;
  }
}
