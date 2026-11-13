#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

// SHA-256 (FIPS 180-4), fed in pieces: what a download is checked against
// while it arrives, with nothing else in the plugin needing a crypto library.
class PhKimodoSha256 {
public:
  PhKimodoSha256();
  void update(const void *data, size_t size);
  // Lower-case hex. The hash is finished by it; update() no more after.
  std::string hex();

private:
  void block(const uint8_t *data);

  std::array<uint32_t, 8> _state{};
  std::array<uint8_t, 64> _buffer{};
  size_t _buffered = 0;
  uint64_t _length = 0; // bytes
};
