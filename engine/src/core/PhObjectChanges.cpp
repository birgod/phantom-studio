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
  std::array<Slot, PhObjectChanges::kKept> slots;
};

Ring &ring() {
  // Never destroyed: objects change until the very end.
  static auto *ring = new Ring;
  return *ring;
}

} // namespace

uint64_t PhObjectChanges::now() { return ring().next.load(); }

void PhObjectChanges::add(uint64_t serial) {
  Ring &all = ring();
  const uint64_t which = all.next.fetch_add(1);
  Slot &slot = all.slots[which % kKept];
  slot.is.store(0);
  slot.serial.store(serial);
  slot.is.store(which + 1);
}

bool PhObjectChanges::since(uint64_t &after, std::vector<uint64_t> &serials) {
  Ring &all = ring();
  const uint64_t until = all.next.load();
  const uint64_t from = after;
  after = until;
  if (until - from > kKept)
    return false;
  serials.reserve(serials.size() + static_cast<size_t>(until - from));
  for (uint64_t which = from; which < until; ++which) {
    const Slot &slot = all.slots[which % kKept];
    // Another thread may be about to write it.
    for (int tries = 0; slot.is.load() < which + 1; ++tries) {
      if (tries == 1000)
        return false;
      std::this_thread::yield();
    }
    const uint64_t serial = slot.serial.load();
    if (slot.is.load() != which + 1)
      return false; // written over meanwhile
    serials.push_back(serial);
  }
  return true;
}
