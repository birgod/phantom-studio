#pragma once

#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

/**
 * @brief Numbers the control thread changes and the audio thread reads
 *
 * The other half of publishing. PhAudioHandover replaces a whole object when
 * the shape of the work changes; this replaces the numbers when only their
 * values do -- turning a knob must not rebuild a chain, and rebuilding one to
 * move a fader would mean a listener position could never be followed at all.
 *
 * **The reader copies.** Handing out a pointer into the live values cannot
 * work: the reader holds it for a whole block while the writer keeps going,
 * and a writer that gets far enough ahead comes back round to the very memory
 * being read. Values that must agree with each other -- a filter's frequency
 * and its Q, the three numbers of a position -- would then be half of one edit
 * and half of another, which is a setting nobody asked for.
 *
 * So a version counter brackets each write, and read() takes a copy and checks
 * the counter did not move. **It commits nothing until it has checked**: a
 * caller that is told the read failed still holds the last complete set it
 * got, and one block of slightly old numbers is inaudible where waiting for a
 * writer is not.
 */
class PH_API PhAudioParameters {
public:
  // A parameter block is a handful of numbers -- a position, a filter's two
  // settings. The cap is what lets read() stage a copy without allocating;
  // anything that needs more than this needs a buffer, not parameters.
  static constexpr size_t kMaxCount = 64;

private:
  // Atomic elements rather than plain floats: the retry makes a half-read
  // copy harmless, but reading it at all has to be defined.
  std::vector<std::atomic<float>> _values;
  std::atomic<uint32_t> _version{0}; // odd while a write is in progress

  static constexpr int kMaxAttempts = 4;

public:
  explicit PhAudioParameters(size_t count)
      : _values(count < kMaxCount ? count : kMaxCount) {
    for (auto &value : _values)
      value.store(0.0f, std::memory_order_relaxed);
  }

  PhAudioParameters(const PhAudioParameters &) = delete;
  PhAudioParameters &operator=(const PhAudioParameters &) = delete;

  size_t count() const { return _values.size(); }

  // ── Control thread ────────────────────────────────────────────────────────

  void publish(const float *values, size_t count) {
    if (!values)
      return;
    const size_t n = count < _values.size() ? count : _values.size();

    _version.fetch_add(1, std::memory_order_relaxed); // now odd
    std::atomic_thread_fence(std::memory_order_release);
    for (size_t i = 0; i < n; ++i)
      _values[i].store(values[i], std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    _version.fetch_add(1, std::memory_order_relaxed); // even again
  }

  // ── Audio thread ──────────────────────────────────────────────────────────

  // Copy the newest complete set into `dest`. False means every attempt caught
  // a write in flight, and `dest` was left exactly as it was.
  bool read(float *dest, size_t count) const {
    if (!dest)
      return false;
    const size_t n = count < _values.size() ? count : _values.size();
    float staged[kMaxCount];

    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
      const uint32_t before = _version.load(std::memory_order_relaxed);
      if (before & 1u)
        continue; // caught mid-write
      std::atomic_thread_fence(std::memory_order_acquire);

      for (size_t i = 0; i < n; ++i)
        staged[i] = _values[i].load(std::memory_order_relaxed);

      std::atomic_thread_fence(std::memory_order_acquire);
      if (_version.load(std::memory_order_relaxed) != before)
        continue;

      for (size_t i = 0; i < n; ++i)
        dest[i] = staged[i];
      return true;
    }
    return false;
  }
};
