#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <vector>

// 16-bit little-endian PCM arriving a piece at a time (an HTTP body as it
// streams): pieces need not end on a sample, so an odd byte waits for the
// next one.
class PH_API PhPcm16Decoder {
public:
  // Appends to `out` the samples these bytes complete.
  void push(const char *bytes, size_t size, std::vector<float> &out);
  void reset() { _held = false; }

private:
  bool _held = false;
  unsigned char _byte = 0;
};
