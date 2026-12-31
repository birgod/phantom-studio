#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

// Where each of thousands of objects is in a list, by PhObject::serial(): for
// what is told of them by the thousand in every step. Those of a scene are
// nearly a row of numbers, so most are found at the first look.
class PhSerialPlaces {
public:
  static constexpr uint32_t kNone = ~0u;

  // Only the first `first` stay, with room for `count` in all.
  void keep(size_t first, size_t count) {
    _serials.resize(first);
    _serials.reserve(count);
    // Half of it stays free.
    _spots.assign(std::bit_ceil(count * 2 + 1), kNone);
    for (size_t at = 0; at < first; ++at)
      _spots[spotOf(_serials[at])] = static_cast<uint32_t>(at);
  }
  // The next one of the list. False when it is in it already, and is not added.
  bool add(uint64_t serial) {
    if (_serials.size() * 2 >= _spots.size())
      keep(_serials.size(), _serials.size() * 2 + 8);
    uint32_t &spot = _spots[spotOf(serial)];
    if (spot != kNone)
      return false;
    spot = static_cast<uint32_t>(_serials.size());
    _serials.push_back(serial);
    return true;
  }
  uint32_t find(uint64_t serial) const {
    return _spots.empty() ? kNone : _spots[spotOf(serial)];
  }

private:
  // Where it is, or the free one it would be at.
  size_t spotOf(uint64_t serial) const {
    size_t spot = serial & (_spots.size() - 1);
    while (_spots[spot] != kNone && _serials[_spots[spot]] != serial)
      spot = (spot + 1) & (_spots.size() - 1);
    return spot;
  }

  std::vector<uint64_t> _serials;
  std::vector<uint32_t> _spots; // a power of two of them
};