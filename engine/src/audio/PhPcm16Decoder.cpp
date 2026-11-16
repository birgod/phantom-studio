#include "audio/PhPcm16Decoder.hpp"

#include <cstdint>

void PhPcm16Decoder::push(const char *bytes, size_t size,
                          std::vector<float> &out) {
  const auto sample = [](unsigned char low, unsigned char high) {
    return float(static_cast<int16_t>(uint16_t(low) | (uint16_t(high) << 8))) /
           32768.0f;
  };
  size_t at = 0;
  if (_held && size > 0) {
    out.push_back(sample(_byte, static_cast<unsigned char>(bytes[0])));
    _held = false;
    at = 1;
  }
  for (; at + 1 < size; at += 2)
    out.push_back(sample(static_cast<unsigned char>(bytes[at]),
                         static_cast<unsigned char>(bytes[at + 1])));
  if (at < size) {
    _byte = static_cast<unsigned char>(bytes[at]);
    _held = true;
  }
}
