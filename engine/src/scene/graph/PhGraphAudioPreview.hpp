#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhAudioBuffer;

// The recent shape of the sound on one pin, for an editor preview: min/max
// columns of fixed duration over a fixed window, the mix of the channels.
//
// Fed from every block the pin carries (PhGraphScene does so each tick for the
// nodes whose preview is open), so the strip covers the real last seconds of
// sound however seldom the editor looks at it. What arrives is drawn as it
// would be heard, at the pace the scene's time goes by: a whole utterance on
// one pin (what an Audio Out is given to play) runs across the strip while it
// plays instead of landing on it all at once.
class PH_API PhGraphAudioPreview {
public:
  static constexpr int kColumns = 240;
  static constexpr double kWindowSeconds = 3.0;

  // Queue `block` to be drawn, unless it is the block already queued (a pin
  // keeps its value between the ticks that set it).
  void append(const std::shared_ptr<const PhAudioBuffer> &block);
  // Draw the next `seconds` of what is queued.
  void advance(double seconds);

  // The finished columns, oldest first, as [min, max, min, max, ...] in
  // -1..1. Fewer than kColumns until the window has filled.
  std::vector<float> peaks() const;
  int sampleRate() const { return _sampleRate; }
  int channels() const { return _channels; }

private:
  void reset(int sampleRate, int channels);
  void fold(float sample);

  std::vector<float> _ring; // 2 * kColumns, written at _head
  int _head = 0;
  int _count = 0;
  // The column being filled.
  float _lo = 1.0f;
  float _hi = -1.0f;
  int64_t _pending = 0;
  int64_t _framesPerColumn = 0;
  // Queued and not yet drawn, mixed down: _queue from _queueFrom on.
  std::vector<float> _queue;
  size_t _queueFrom = 0;
  double _carry = 0.0; // the part of a frame owed from the last advance
  int _sampleRate = 0;
  int _channels = 0;
  const void *_lastBlock = nullptr;
  int64_t _lastPts = 0;
};
