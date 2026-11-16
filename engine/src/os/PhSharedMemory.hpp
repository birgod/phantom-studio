#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// A block of memory other programs on this machine open by name: POSIX shared
// memory (shm_open, "/name") or a Windows file mapping ("Local\name"). Python's
// multiprocessing.shared_memory, TouchDesigner's Shared Mem TOPs and anything
// with mmap open the same block by the same name.
//
// The one who makes it removes the name when it goes (on Windows the block
// lives while anyone holds it open); a block opened that was already there is
// left as it is.
class PH_API PhSharedMemory {
public:
  ~PhSharedMemory();
  PhSharedMemory(const PhSharedMemory &) = delete;
  PhSharedMemory &operator=(const PhSharedMemory &) = delete;

  // A block of at least `size` bytes by `name` (letters, digits, - _ .), made
  // if there is none. One already there and too small is an error, not grown:
  // whoever has it open would be left looking at the old size.
  static std::unique_ptr<PhSharedMemory>
  create(std::string_view name, size_t size, std::string *error = nullptr);
  // The block by `name` if there is one, at its own size.
  static std::unique_ptr<PhSharedMemory> open(std::string_view name,
                                              std::string *error = nullptr);

  uint8_t *data() const;
  size_t size() const;
  const std::string &name() const;
  bool madeHere() const;

  // A message as the Shared Memory nodes write it, so a reader in another
  // program knows when there is a new one and never reads half of one:
  //
  //   char[4] "PHSM", uint32 version (1), uint64 sequence, uint64 length,
  //   int64 time (ns, this machine's steady clock), then `length` bytes.
  //
  // Little endian. The sequence is odd while a message is being written and
  // goes up by two for each: read it, the length and the bytes, then the
  // sequence again, and keep what was read only if both were the same and
  // even.
  static constexpr size_t kHeaderSize = 32;
  // False when it does not fit.
  bool writeMessage(std::string_view bytes, int64_t timeNs);
  struct Message {
    uint64_t sequence = 0;
    int64_t timeNs = 0;
    std::string bytes;
  };
  // The message there, unless it is the one numbered `after`; nothing when
  // there is none, it is half written, or it is not in this layout.
  std::optional<Message> readMessage(uint64_t after = 0) const;

private:
  PhSharedMemory();
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
