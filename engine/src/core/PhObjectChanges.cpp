#include "core/PhObjectChanges.hpp"

#include <array>
#include <atomic>
#include <thread>

namespace {

struct Slot {
  // One more than which of all changes is in it; 0 while it is written.
  std::atomic<uint64_t> is{0};
  std::atomic<uint64_t> serial{0};
};

struct Ring {
  std::atomic<uint64_t> next{0};
  // Nobody has been told of those from here on, nor begins before them.
  std::atomic<uint64_t> asked{0};
  std::array<Slot, PhObjectChanges::kKept> slots;
};

Ring &ring() {
  // Never destroyed: objects change until the very end.
  static auto *ring = new Ring;
  return *ring;
}

// Up to where all are, for one who asks.
uint64_t ask(Ring &all) {
  const uint64_t until = all.next.load();
  for (uint64_t before = all.asked.load(); before < until;)
    if (all.asked.compare_exchange_weak(before, until))
      break;
  // ⚠️ Before the objects are looked at, as add() looks at `asked` after the
  // object has changed: one of the two sees what the other did.
  std::atomic_thread_fence(std::memory_order_seq_cst);
  return until;
}

uint64_t put(Ring &all, uint64_t serial) {
  const uint64_t which = all.next.fetch_add(1);
  Slot &slot = all.slots[which % PhObjectChanges::kKept];
  // Thousands of times in every step: no more of an order than whoever reads
  // it needs, to know a serial for the one of `is`.
  slot.is.store(0, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  slot.serial.store(serial, std::memory_order_relaxed);
  slot.is.store(which + 1, std::memory_order_release);
  return which + 1;
}

} // namespace

uint64_t PhObjectChanges::now() { return ask(ring()); }

void PhObjectChanges::add(uint64_t serial) { put(ring(), serial); }

void PhObjectChanges::add(uint64_t serial, std::atomic<uint64_t> &last) {
  Ring &all = ring();
  std::atomic_thread_fence(std::memory_order_seq_cst);
  if (last.load(std::memory_order_relaxed) <=
      all.asked.load(std::memory_order_relaxed))
    last.store(put(all, serial), std::memory_order_relaxed);
}

bool PhObjectChanges::since(uint64_t &after, std::vector<uint64_t> &serials) {
  Ring &all = ring();
  const uint64_t until = ask(all);
  const uint64_t from = after;
  after = until;
  if (until - from > kKept)
    return false;
  serials.reserve(serials.size() + static_cast<size_t>(until - from));
  for (uint64_t which = from; which < until; ++which) {
    const Slot &slot = all.slots[which % kKept];
    // Another thread may be about to write it.
    for (int tries = 0; slot.is.load(std::memory_order_acquire) < which + 1;
         ++tries) {
      if (tries == 1000)
        return false;
      std::this_thread::yield();
    }
    const uint64_t serial = slot.serial.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (slot.is.load(std::memory_order_relaxed) != which + 1)
      return false; // written over meanwhile
    serials.push_back(serial);
  }
  return true;
}
