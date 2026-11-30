#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

// Small hash combiners for building change-detection signatures (e.g. deciding
// whether a cached GPU render is still valid for its inputs). Not stable across
// runs or builds: use these to compare values within one process, never to
// serialize.
namespace PhHash {

inline void combine(uint64_t &seed, uint64_t value) {
  seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

// Hashes the bit patterns, so values that compare equal but differ in bits
// (-0.0 vs 0.0, distinct NaNs) hash apart. That only ever costs a redundant
// recompute, never a missed one.
inline void combineFloats(uint64_t &seed, const float *values, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    uint32_t bits = 0;
    std::memcpy(&bits, &values[i], sizeof(bits));
    combine(seed, bits);
  }
}

// A signature built as text would be (`stream << id << ':' << size`), but
// folded into a hash as it goes: formatting a few hundred bodies' worth of
// numbers to compare them cost milliseconds a frame.
class Stream {
public:
  Stream &operator<<(std::string_view text) {
    combine(_seed, std::hash<std::string_view>{}(text));
    return *this;
  }
  Stream &operator<<(const char *text) {
    return *this << std::string_view(text);
  }
  Stream &operator<<(const std::string &text) {
    return *this << std::string_view(text);
  }
  template <typename T>
    requires std::is_integral_v<T>
  Stream &operator<<(T value) {
    combine(_seed, static_cast<uint64_t>(value));
    return *this;
  }
  Stream &operator<<(float value) {
    combine(_seed, std::bit_cast<uint32_t>(value));
    return *this;
  }
  Stream &operator<<(double value) {
    combine(_seed, std::bit_cast<uint64_t>(value));
    return *this;
  }
  Stream &operator<<(const void *pointer) {
    combine(_seed, reinterpret_cast<uintptr_t>(pointer));
    return *this;
  }
  // The engine's vectors and matrices, by their Eigen view.
  template <typename T>
    requires requires(const T &v) { v.toEigen(); }
  Stream &operator<<(const T &values) {
    return *this << values.toEigen();
  }
  // Eigen's, element by element.
  template <typename T>
    requires(!requires(const T &v) { v.toEigen(); }) && requires(const T &v) {
      v.size();
      v(0);
    }
  Stream &operator<<(const T &values) {
    for (decltype(values.size()) i = 0; i < values.size(); ++i)
      *this << static_cast<float>(values(i));
    return *this;
  }

  uint64_t value() const { return _seed; }

private:
  uint64_t _seed = 0;
};

} // namespace PhHash
