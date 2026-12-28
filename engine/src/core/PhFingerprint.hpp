#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

// A number for what some bytes hold: the same in every run and build (PhHash is
// not), and as fast as memory is read. Four lanes of eight bytes each, as
// xxHash has them. What is on a disk is known by it: it must stay as it is.
class PhFingerprint {
public:
  void add(const void *data, size_t size) {
    constexpr uint64_t kFirst = 0x9e3779b185ebca87ULL;
    constexpr uint64_t kSecond = 0xc2b2ae3d27d4eb4fULL;
    const auto *at = static_cast<const uint8_t *>(data);
    const uint64_t length = size;
    uint64_t lanes[4] = {_value ^ kFirst, _value + kSecond, _value,
                         _value - kFirst};
    const auto take = [&](const uint8_t *from) {
      for (int lane = 0; lane < 4; ++lane) {
        uint64_t word = 0;
        std::memcpy(&word, from + lane * sizeof(word), sizeof(word));
        lanes[lane] = std::rotl(lanes[lane] + word * kSecond, 31) * kFirst;
      }
    };
    for (; size >= 32; size -= 32, at += 32)
      take(at);
    if (size > 0) {
      uint8_t rest[32] = {};
      std::memcpy(rest, at, size);
      take(rest);
    }
    for (const uint64_t lane : lanes)
      _value = stirred(_value ^ lane) * kFirst;
    _value = stirred(_value ^ length);
  }
  template <typename T> void add(const T &value) { add(&value, sizeof(value)); }
  uint64_t value() const { return _value; }

private:
  static uint64_t stirred(uint64_t value) {
    value = (value ^ (value >> 33)) * 0xff51afd7ed558ccdULL;
    value = (value ^ (value >> 33)) * 0xc4ceb9fe1a85ec53ULL;
    return value ^ (value >> 33);
  }

  uint64_t _value = 0x27d4eb2f165667c5ULL;
};
