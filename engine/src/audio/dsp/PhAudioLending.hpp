#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

/**
 * @brief The newest of something large, lent to whoever plays
 *
 * One thread puts in another whenever it has one: the next picture of a video.
 * Any number of processors borrow the last for a block, and give it back. None
 * of them waits, and none is ever the one to let go of the old ones.
 *
 * PhAudioHandover is for one processor; this is for a patch that plays on two
 * buses, is in every voice, or is built anew while the old one runs.
 */
template <typename T> class PhAudioLending {
private:
  struct Slot {
    std::shared_ptr<const T> held;
    uint64_t number = 0;
    std::atomic<int> readers{0};
  };
  mutable std::array<Slot, 4> _slots;
  std::atomic<int> _current{-1};
  uint64_t _count = 0; // of whoever puts

public:
  class Loan {
  private:
    Slot *_slot;

  public:
    explicit Loan(Slot *slot) : _slot(slot) {}
    ~Loan() {
      if (_slot)
        _slot->readers.fetch_sub(1);
    }
    Loan(const Loan &) = delete;
    Loan &operator=(const Loan &) = delete;

    // Null when there is none.
    const T *get() const { return _slot ? _slot->held.get() : nullptr; }
    // Another for each that was put in; 0 before the first.
    uint64_t number() const { return _slot ? _slot->number : 0; }
  };

  // From one thread. False when all the old ones are still lent, and it is to
  // be tried again a frame later.
  bool put(std::shared_ptr<const T> next) {
    const int current = _current.load();
    for (int i = 0; i < static_cast<int>(_slots.size()); ++i) {
      Slot &slot = _slots[static_cast<size_t>(i)];
      if (i == current || slot.readers.load() != 0)
        continue;
      slot.held = std::move(next);
      slot.number = ++_count;
      _current.store(i);
      // Whoever comes to an old one now sees that it is, and leaves it alone.
      for (int k = 0; k < static_cast<int>(_slots.size()); ++k)
        if (Slot &old = _slots[static_cast<size_t>(k)];
            k != i && old.readers.load() == 0)
          old.held.reset();
      return true;
    }
    return false;
  }

  // From any. For no longer than a block.
  Loan borrow() const {
    for (;;) {
      const int current = _current.load();
      if (current < 0)
        return Loan(nullptr);
      Slot &slot = _slots[static_cast<size_t>(current)];
      slot.readers.fetch_add(1);
      if (_current.load() == current)
        return Loan(&slot);
      slot.readers.fetch_sub(1); // another came meanwhile
    }
  }
};
