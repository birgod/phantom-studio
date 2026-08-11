#pragma once

#include <atomic>
#include <memory>
#include <utility>

/**
 * @brief Hand an object to the audio thread without making it wait
 *
 * The control thread builds a whole new value, publishes it, and takes the old
 * one back to destroy. The audio thread only ever exchanges pointers: it never
 * allocates, never frees, never blocks, and never sees a half-built value.
 *
 * This is what replaces a mutex around shared state. A lock is not slow here,
 * it is *unbounded* -- whoever holds it decides how long the device waits, and
 * a device that waits produces a dropout.
 *
 * The audio thread takes a new value only when it has somewhere to put the old
 * one, so at most one swap is ever in flight and nothing is ever dropped or
 * leaked. Publishing twice before the audio thread looks is fine: the value it
 * never saw is destroyed by the thread that made it.
 */
template <typename T> class PhAudioHandover {
private:
  std::atomic<T *> _pending{nullptr};
  std::atomic<T *> _retired{nullptr};

  T *_current = nullptr;  // audio thread only
  T *_toRetire = nullptr; // audio thread only

public:
  PhAudioHandover() = default;

  ~PhAudioHandover() {
    delete _pending.exchange(nullptr);
    delete _retired.exchange(nullptr);
    delete _toRetire;
    delete _current;
  }

  PhAudioHandover(const PhAudioHandover &) = delete;
  PhAudioHandover &operator=(const PhAudioHandover &) = delete;

  // ── Control thread ────────────────────────────────────────────────────────

  void publish(std::unique_ptr<T> next) {
    collect();
    // Anything the audio thread never picked up is still ours to destroy.
    std::unique_ptr<T> unseen(
        _pending.exchange(next.release(), std::memory_order_release));
  }

  // Destroy whatever the audio thread has handed back. Cheap and idempotent;
  // call it from any control-thread entry point.
  void collect() {
    std::unique_ptr<T> retired(
        _retired.exchange(nullptr, std::memory_order_acquire));
  }

  bool hasPending() const {
    return _pending.load(std::memory_order_acquire) != nullptr;
  }

  // ── Audio thread ──────────────────────────────────────────────────────────

  // Take the newest published value, if any, and return what is now current.
  // Null until something has been published.
  T *acquire() {
    // Hand back what was swapped out earlier, once the slot is free.
    if (_toRetire && _retired.load(std::memory_order_relaxed) == nullptr) {
      _retired.store(std::exchange(_toRetire, nullptr),
                     std::memory_order_release);
    }
    // Only take a new one while there is room to put the old one, which bounds
    // this to a single swap in flight rather than a growing pile.
    if (!_toRetire) {
      if (T *next = _pending.exchange(nullptr, std::memory_order_acquire)) {
        _toRetire = _current;
        _current = next;
      }
    }
    return _current;
  }

  T *current() const { return _current; }
};
