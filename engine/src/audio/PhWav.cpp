#include "PhWav.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace {
void put16(std::string &out, uint16_t value) {
  out.push_back(static_cast<char>(value & 0xFF));
  out.push_back(static_cast<char>(value >> 8));
}
void put32(std::string &out, uint32_t value) {
  for (int i = 0; i < 4; ++i)
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
}

uint32_t get(const std::string &in, size_t at, int bytes) {
  uint32_t value = 0;
  for (int i = 0; i < bytes; ++i)
    value |= uint32_t(static_cast<unsigned char>(in[at + i])) << (8 * i);
  return value;
}

bool fail(std::string *error, const char *why) {
  if (error)
    *error = why;
  return false;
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

bool phDecodeWav(const std::string &bytes, PhWavAudio &audio,
                 std::string *error) {
  audio = {};
  if (bytes.size() < 12 || bytes.compare(0, 4, "RIFF") != 0 ||
      bytes.compare(8, 4, "WAVE") != 0)
    return fail(error, "not a WAV file");
  int format = 0;
  int channels = 0;
  int sampleRate = 0;
  int bits = 0;
  size_t data = 0;
  size_t dataBytes = 0;
  for (size_t at = 12; at + 8 <= bytes.size();) {
    const std::string id = bytes.substr(at, 4);
    const size_t size = get(bytes, at + 4, 4);
    const size_t body = at + 8;
    if (id == "fmt " && size >= 16 && body + size <= bytes.size()) {
      format = static_cast<int>(get(bytes, body, 2));
      channels = static_cast<int>(get(bytes, body + 2, 2));
      sampleRate = static_cast<int>(get(bytes, body + 4, 4));
      bits = static_cast<int>(get(bytes, body + 14, 2));
      // WAVE_FORMAT_EXTENSIBLE names the real format in its sub-format GUID.
      if (format == 0xFFFE && size >= 26)
        format = static_cast<int>(get(bytes, body + 24, 2));
    } else if (id == "data") {
      data = body;
      // A stream written before its length was known says 0 or too much.
      dataBytes = std::min(size, bytes.size() - body);
      if (size == 0)
        dataBytes = bytes.size() - body;
      break;
    }
    at = body + size + (size & 1);
  }
  if (channels <= 0 || sampleRate <= 0)
    return fail(error, "WAV file has no format chunk");
  if (data == 0)
    return fail(error, "WAV file has no data chunk");
  const bool pcm =
      format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
  const bool floating = format == 3 && (bits == 32 || bits == 64);
  if (!pcm && !floating)
    return fail(error, "WAV sample format is not PCM or float");
  const int width = bits / 8;
  const size_t count = dataBytes / width / channels * channels;
  audio.samples.resize(count);
  for (size_t i = 0; i < count; ++i) {
    const size_t at = data + i * width;
    float value = 0;
    if (floating && bits == 32) {
      const uint32_t raw = get(bytes, at, 4);
      std::memcpy(&value, &raw, 4);
    } else if (floating) {
      uint64_t raw =
          get(bytes, at, 4) | (uint64_t(get(bytes, at + 4, 4)) << 32);
      double wide;
      std::memcpy(&wide, &raw, 8);
      value = static_cast<float>(wide);
    } else if (bits == 8) {
      value = (float(static_cast<unsigned char>(bytes[at])) - 128.0f) / 128.0f;
    } else {
      // Sign-extend from the top byte.
      const uint32_t raw = get(bytes, at, width) << (32 - bits);
      value = float(static_cast<int32_t>(raw)) / 2147483648.0f;
    }
    audio.samples[i] = value;
  }
  audio.channels = channels;
  audio.sampleRate = sampleRate;
  return true;
}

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
