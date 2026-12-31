#pragma once

#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// Which objects told that they changed, everywhere in the program: for who
// keeps something of thousands of them and wants to know which of those to look
// at again, without asking each. Any thread.
class PH_API PhObjectChanges {
public:
  // From here on.
  static uint64_t now();
  // Adds PhObject::serial() of each that told since `after`, once or more, and
  // brings `after` up to now. False when that is too long ago to say: any of
  // them may have.
  static bool since(uint64_t &after, std::vector<uint64_t> &serials);

  // One that may have, by who changed it: not every setter tells
  // (PhObject::noteChange).
  static void add(uint64_t serial);
  // The same, by the object itself, which keeps in `last` when it did so (0 at
  // first). It is told of once for as long as nobody has asked: what moves in
  // every step says so several times in each.
  static void add(uint64_t serial, std::atomic<uint64_t> &last);

  static constexpr size_t kKept = 1 << 15;
};
