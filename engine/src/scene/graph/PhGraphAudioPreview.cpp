#include "PhGraphAudioPreview.hpp"
#include "PhAudioBuffer.hpp"
#include <algorithm>
#include <cmath>

void PhGraphAudioPreview::reset(int sampleRate, int channels) {
  _ring.assign(2 * kColumns, 0.0f);
  _head = 0;
  _count = 0;
  _lo = 1.0f;
  _hi = -1.0f;
  _pending = 0;
  _sampleRate = sampleRate;
  _channels = channels;
  _framesPerColumn = std::max<int64_t>(
      1, std::llround(sampleRate * kWindowSeconds / kColumns));
}

void PhGraphAudioPreview::append(
    const std::shared_ptr<const PhAudioBuffer> &block) {
  if (!block || !block->isValid() || block->sampleRate() <= 0)
    return;
  if (block.get() == _lastBlock && block->ptsNs() == _lastPts)
    return;
  _lastBlock = block.get();
  _lastPts = block->ptsNs();
  if (block->sampleRate() != _sampleRate || block->channels() != _channels)
    reset(block->sampleRate(), block->channels());

  const auto &samples = block->samples();
  const int channels = _channels;
  const int frames = block->frameCount();
  for (int f = 0; f < frames; ++f) {
    float s = 0.0f;
    for (int ch = 0; ch < channels; ++ch)
      s += samples[static_cast<size_t>(f) * channels + ch];
    s /= static_cast<float>(channels);
    _lo = std::min(_lo, s);
    _hi = std::max(_hi, s);
    if (++_pending < _framesPerColumn)
      continue;
    _ring[2 * _head] = std::clamp(_lo, -1.0f, 1.0f);
    _ring[2 * _head + 1] = std::clamp(_hi, -1.0f, 1.0f);
    _head = (_head + 1) % kColumns;
    _count = std::min(_count + 1, kColumns);
    _lo = 1.0f;
    _hi = -1.0f;
    _pending = 0;
  }
}

std::vector<float> PhGraphAudioPreview::peaks() const {
  std::vector<float> out;
  out.reserve(2 * static_cast<size_t>(_count));
  const int first = (_head - _count + kColumns) % kColumns;
  for (int i = 0; i < _count; ++i) {
    const int c = (first + i) % kColumns;
    out.push_back(_ring[2 * c]);
    out.push_back(_ring[2 * c + 1]);
  }
  return out;
}
