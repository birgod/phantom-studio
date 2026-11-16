#pragma once

#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstdint>
#include <vector>

/**
 * @brief Audio handed from one clock to another
 *
 * Two devices never share a clock. Over an hour one of them produces or takes
 * a few thousand more frames than the other, and whatever sits between them
 * either runs dry or overflows. This is what sits between them: a ring one
 * thread writes at its own pace and another reads at its own, where the reader
 * speeds up or slows down by a fraction of a percent to keep the ring about as
 * full as it was asked to be. The drift is absorbed continuously, as a pitch
 * change far too small to hear, instead of as a click every few minutes.
 *
 * It costs two things, and both are why this is used only where two clocks
 * actually meet. **A buffer**: the two sides run at unrelated moments, so
 * something has to be in the ring, and that is latency. **A start**: reading
 * an empty ring would leave it underrun with only that fraction of a percent
 * to climb out by, so nothing is read until the ring has reached its target
 * once, and again after it has run dry.
 *
 * Single producer, single consumer, no locks: positions count samples and
 * never wrap, so full and empty are different states.
 */
class PH_API PhAudioClockBridge {
public:
  // Control thread, before either side runs. `channels` is the width both
  // sides use; converting widths is the caller's business.
  void reset(int sampleRate, int channels, double targetLatency);

  int sampleRate() const { return _sampleRate; }
  int channels() const { return _channels; }

  // Writer thread. Interleaved frames at channels(). Returns how many were
  // stored; the rest had nowhere to go, and are counted in overrunFrames().
  int write(const float *frames, int frameCount);

  // Reader thread. Up to `frameCount` interleaved frames into `out`, returning
  // how many were produced -- none while the ring is still filling.
  int read(float *out, int frameCount);

  // Reader thread. Throw away what is buffered, and fill again before the
  // next read: for a reader that is being fed some other way meanwhile, so
  // that what was in the ring is not heard late when it comes back to it.
  void drain();

  // Seconds buffered right now. Settles near the target.
  double latency() const;
  void setTargetLatency(double seconds);
  double targetLatency() const { return _targetLatency.load(); }

  // What drift correction is doing: 1.0 means the two clocks agree, above 1.0
  // means the writer is ahead and the reader is catching up.
  double readRatio() const { return _ratio.load(); }

  // Frames the writer could not store because the reader was not draining.
  uint64_t overrunFrames() const { return _overrun.load(); }

private:
  float peek(size_t offset) const {
    return _ring[(_read.load(std::memory_order_relaxed) + offset) %
                 _ring.size()];
  }
  uint64_t fill() const {
    return _write.load(std::memory_order_acquire) -
           _read.load(std::memory_order_acquire);
  }

  int _sampleRate = 48000;
  int _channels = 2;
  std::vector<float> _ring;
  std::atomic<uint64_t> _write{0};
  std::atomic<uint64_t> _read{0};
  std::atomic<uint64_t> _overrun{0};

  std::atomic<double> _targetLatency{0.02};
  std::atomic<double> _ratio{1.0};
  // Reader thread only.
  bool _primed = false;
  double _phase = 0.0; // fractional position between two frames
};
