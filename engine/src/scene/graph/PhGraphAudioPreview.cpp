#include "scene/graph/PhGraphAudioPreview.hpp"

#include "audio/PhAudioBuffer.hpp"

#include <algorithm>
#include <cmath>

namespace {
// A stream (a microphone) arrives about as fast as it is drawn, but the two
// clocks are not the same clock: beyond this much queued, drawing runs a
// little fast so the strip never drifts behind what is heard.
constexpr double kCatchUpSeconds = 0.5;
constexpr double kCatchUpRate = 1.01;
// More than this queued is dropped from the front: the strip would only show
// the oldest of it long after it mattered.
constexpr double kMaxQueueSeconds = 120.0;
} // namespace

void PhGraphAudioPreview::reset(int sampleRate, int channels) {
  _ring.assign(2 * kColumns, 0.0f);
  _head = 0;
  _count = 0;
  _lo = 1.0f;
  _hi = -1.0f;
  _pending = 0;
  _queue.clear();
  _queueFrom = 0;
  _carry = 0.0;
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
  _queue.reserve(_queue.size() + static_cast<size_t>(frames));
  for (int f = 0; f < frames; ++f) {
    float s = 0.0f;
    for (int ch = 0; ch < channels; ++ch)
      s += samples[static_cast<size_t>(f) * channels + ch];
    _queue.push_back(s / static_cast<float>(channels));
  }
  const auto limit = static_cast<size_t>(kMaxQueueSeconds * _sampleRate);
  if (_queue.size() - _queueFrom > limit)
    _queueFrom = _queue.size() - limit;
}

void PhGraphAudioPreview::advance(double seconds) {
  const size_t queued = _queue.size() - _queueFrom;
  if (_sampleRate <= 0 || queued == 0 || seconds <= 0.0) {
    // Nothing waiting: the strip holds still rather than inventing silence a
    // stream might yet fill.
    _carry = 0.0;
    return;
  }
  const double rate =
      queued > kCatchUpSeconds * _sampleRate ? kCatchUpRate : 1.0;
  const double due = seconds * _sampleRate * rate + _carry;
  const size_t frames = std::min(queued, static_cast<size_t>(due));
  _carry = frames == queued ? 0.0 : due - static_cast<double>(frames);
  for (size_t i = 0; i < frames; ++i)
    fold(_queue[_queueFrom + i]);
  _queueFrom += frames;
  // Keep the drawn part from piling up in front of what is left.
  if (_queueFrom == _queue.size()) {
    _queue.clear();
    _queueFrom = 0;
  } else if (_queueFrom > _queue.size() / 2) {
    _queue.erase(_queue.begin(),
                 _queue.begin() + static_cast<std::ptrdiff_t>(_queueFrom));
    _queueFrom = 0;
  }
}

void PhGraphAudioPreview::fold(float sample) {
  _lo = std::min(_lo, sample);
  _hi = std::max(_hi, sample);
  if (++_pending < _framesPerColumn)
    return;
  _ring[2 * _head] = std::clamp(_lo, -1.0f, 1.0f);
  _ring[2 * _head + 1] = std::clamp(_hi, -1.0f, 1.0f);
  _head = (_head + 1) % kColumns;
  _count = std::min(_count + 1, kColumns);
  _lo = 1.0f;
  _hi = -1.0f;
  _pending = 0;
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
