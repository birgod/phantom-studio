#include "PhWav.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {
void put16(std::string &out, uint16_t value) {
  out.push_back(static_cast<char>(value & 0xFF));
  out.push_back(static_cast<char>(value >> 8));
}
void put32(std::string &out, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
}
} // namespace

std::string phEncodeWav(const float *samples, size_t frames, int channels,
                        int sampleRate) {
  channels = std::max(1, channels);
  const uint32_t dataBytes = static_cast<uint32_t>(frames * channels * 2);
  std::string out;
  out.reserve(44 + dataBytes);
  out += "RIFF";
  put32(out, 36 + dataBytes);
  out += "WAVEfmt ";
  put32(out, 16); // PCM header
  put16(out, 1);  // PCM
  put16(out, static_cast<uint16_t>(channels));
  put32(out, static_cast<uint32_t>(sampleRate));
  put32(out, static_cast<uint32_t>(sampleRate * channels * 2));
  put16(out, static_cast<uint16_t>(channels * 2));
  put16(out, 16);
  out += "data";
  put32(out, dataBytes);
  for (size_t i = 0; i < frames * channels; ++i) {
    const float clamped = std::clamp(samples ? samples[i] : 0.0f, -1.0f, 1.0f);
    put16(out, static_cast<uint16_t>(
                   static_cast<int16_t>(std::lround(clamped * 32767.0f))));
  }
  return out;
}
