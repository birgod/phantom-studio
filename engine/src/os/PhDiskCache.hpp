#pragma once

#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>

// What took long to make, on this computer's disk, so that it is made once and
// not each time a project is opened. A key says what it was made of: whoever
// makes it has it from a fingerprint of that (PhFingerprint). Any thread.
class PH_API PhDiskCache {
public:
  // In a folder of its own, a virtual path. Once there is more than `mostBytes`
  // in it, what was not read for longest goes.
  PhDiskCache(std::string folder, uintmax_t mostBytes);

  // Nothing where none was kept, or not all of it is there.
  std::optional<std::string> read(const std::string &key) const;
  void keep(const std::string &key, std::string bytes) const;

private:
  std::string pathOf(const std::string &key) const;
  void sweep() const;

  std::string _folder;
  uintmax_t _mostBytes;
  mutable std::atomic<uint32_t> _kept{0};
};
