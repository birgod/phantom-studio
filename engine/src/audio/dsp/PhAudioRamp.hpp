#pragma once

#include <algorithm>
#include <cmath>

/**
 * @brief Follows a ramp: when it begins, for how long it has gone on, and when
 * it will be through
 *
 * One is from 0 to 1 or back, over and over like a Phasor's, or once after
 * having rested at an end. It has begun where it jumps back, whether it got to
 * its end or not. Realtime-safe.
 */
class PhAudioRamp {
private:
  double _ease = 1.0;
  double _last = 0.0;
  double _slope = 0.0; // in a sample, as it has been lately
  double _elapsed = 0.0;
  bool _started = false;
  bool _still = false;

public:
  PhAudioRamp() = default;
  // The numbers of a slow ramp are too coarse to tell its speed from two.
  explicit PhAudioRamp(int sampleRate)
      : _ease(1.0 - std::exp(-1.0 / (0.005 * sampleRate))) {}

  // The next sample of it. True where a ramp begins.
  bool next(double x) {
    const double moved = x - _last;
    const bool wasAtAnEnd = _last <= 0.0 || _last >= 1.0;
    const bool wasStill = _still;
    _last = x;
    _still = moved == 0.0;
    const bool isAtAnEnd = x <= 0.0 || x >= 1.0;
    if (!_started) {
      _started = true;
      // Waiting there or on its way: the next one tells.
      _still = isAtAnEnd;
      _elapsed = 0.0;
      return !isAtAnEnd;
    }
    const bool jumped =
        std::abs(moved) > 0.5 ||
        (moved * _slope < 0.0 && std::abs(moved) > 8.0 * std::abs(_slope));
    if (jumped && wasStill && wasAtAnEnd && isAtAnEnd) {
      // One that was through is put back to begin again later.
      _still = true;
      return false;
    }
    if (jumped) {
      // As far as it went if it came round the end; otherwise it was put back,
      // which says nothing of how fast it goes.
      const double round = moved < 0.0 ? moved + 1.0 : moved - 1.0;
      if (round * _slope > 0.0 && std::abs(round) < 2.0 * std::abs(_slope))
        _slope += (round - _slope) * _ease;
      // It began between two samples.
      const double from = _slope < 0.0 ? 1.0 - x : x;
      _elapsed =
          _slope != 0.0 ? std::clamp(from / std::abs(_slope), 0.0, 1.0) : 0.0;
      _still = false;
      return true;
    }
    if (moved != 0.0) {
      // A ramp that starts, or turns, is as fast as it is.
      if (_slope == 0.0 || moved * _slope < 0.0 || (wasStill && wasAtAnEnd))
        _slope = moved;
      else
        _slope += (moved - _slope) * _ease;
      if (wasStill && wasAtAnEnd) {
        _elapsed = 1.0;
        return true;
      }
    } else if (!isAtAnEnd) {
      _slope += (moved - _slope) * _ease;
    }
    _elapsed += 1.0;
    return false;
  }

  // Waiting at 0 or 1.
  bool isResting() const {
    return !_started || (_still && (_last <= 0.0 || _last >= 1.0));
  }
  // Samples since it began.
  double elapsed() const { return isResting() ? 0.0 : _elapsed; }
  // Samples until it is through, at the speed it has; 0 while it rests.
  double remaining() const {
    if (isResting() || _slope == 0.0)
      return 0.0;
    const double left = _slope > 0.0 ? 1.0 - _last : _last;
    return std::clamp(left / std::abs(_slope), 0.0, 1e12);
  }
};
