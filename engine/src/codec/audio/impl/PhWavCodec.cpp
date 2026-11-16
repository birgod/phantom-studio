#include "codec/audio/impl/PhWavCodec.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

namespace {
void put16(PhByteArray &out, uint16_t value) {
  const uint8_t bytes[] = {static_cast<uint8_t>(value & 0xFF),
                           static_cast<uint8_t>(value >> 8)};
  out.append(bytes, 2);
}
void put32(PhByteArray &out, uint32_t value) {
  uint8_t bytes[4];
  for (int i = 0; i < 4; ++i)
    bytes[i] = static_cast<uint8_t>((value >> (8 * i)) & 0xFF);
  out.append(bytes, 4);
}
void putTag(PhByteArray &out, const char *tag) {
  out.append(reinterpret_cast<const uint8_t *>(tag), 4);
}

uint32_t get(const uint8_t *in, size_t at, int bytes) {
  uint32_t value = 0;
  for (int i = 0; i < bytes; ++i)
    value |= uint32_t(in[at + i]) << (8 * i);
  return value;
}

bool tagIs(const uint8_t *in, size_t at, const char *tag) {
  return std::memcmp(in + at, tag, 4) == 0;
}

bool fail(std::string *error, const char *why) {
  if (error)
    *error = why;
  return false;
}
} // namespace

const std::vector<std::string> &PhWavCodec::extensions() const {
  static const std::vector<std::string> extensions = {"wav"};
  return extensions;
}

bool PhWavCodec::canDecode(const uint8_t *header, size_t headerSize,
                           const char *ext) const {
  if (header && headerSize >= 12)
    return tagIs(header, 0, "RIFF") && tagIs(header, 8, "WAVE");
  return ext && std::string_view(ext) == "wav";
}

bool PhWavCodec::decode(const uint8_t *data, size_t size,
                        PhAudioDecodeResult &out, std::string *error) const {
  out = {};
  if (!data || size < 12 || !tagIs(data, 0, "RIFF") || !tagIs(data, 8, "WAVE"))
    return fail(error, "not a WAV file");
  int format = 0;
  int channels = 0;
  int sampleRate = 0;
  int bits = 0;
  size_t body = 0;
  size_t bodyBytes = 0;
  for (size_t at = 12; at + 8 <= size;) {
    const size_t chunk = get(data, at + 4, 4);
    const size_t start = at + 8;
    if (tagIs(data, at, "fmt ") && chunk >= 16 && start + chunk <= size) {
      format = static_cast<int>(get(data, start, 2));
      channels = static_cast<int>(get(data, start + 2, 2));
      sampleRate = static_cast<int>(get(data, start + 4, 4));
      bits = static_cast<int>(get(data, start + 14, 2));
      // WAVE_FORMAT_EXTENSIBLE names the real format in its sub-format GUID.
      if (format == 0xFFFE && chunk >= 26)
        format = static_cast<int>(get(data, start + 24, 2));
    } else if (tagIs(data, at, "data")) {
      body = start;
      // A stream written before its length was known says 0 or too much.
      bodyBytes = chunk == 0 ? size - start : std::min(chunk, size - start);
      break;
    }
    at = start + chunk + (chunk & 1);
  }
  if (channels <= 0 || sampleRate <= 0)
    return fail(error, "WAV file has no format chunk");
  if (body == 0)
    return fail(error, "WAV file has no data chunk");
  const bool pcm =
      format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
  const bool floating = format == 3 && (bits == 32 || bits == 64);
  if (!pcm && !floating)
    return fail(error, "WAV sample format is not PCM or float");
  const int width = bits / 8;
  const size_t count = bodyBytes / width / channels * channels;
  out.samples.resize(count);
  for (size_t i = 0; i < count; ++i) {
    const size_t at = body + i * width;
    float value = 0;
    if (floating && bits == 32) {
      const uint32_t raw = get(data, at, 4);
      std::memcpy(&value, &raw, 4);
    } else if (floating) {
      const uint64_t raw =
          get(data, at, 4) | (uint64_t(get(data, at + 4, 4)) << 32);
      double wide;
      std::memcpy(&wide, &raw, 8);
      value = static_cast<float>(wide);
    } else if (bits == 8) {
      value = (float(data[at]) - 128.0f) / 128.0f;
    } else {
      // Sign-extend from the top byte.
      const uint32_t raw = get(data, at, width) << (32 - bits);
      value = float(static_cast<int32_t>(raw)) / 2147483648.0f;
    }
    out.samples[i] = value;
  }
  out.channels = channels;
  out.sampleRate = sampleRate;
  return true;
}

bool PhWavCodec::canEncode(const char *ext) const {
  return ext && std::string_view(ext) == "wav";
}

bool PhWavCodec::encode(const PhAudioEncodeInput &in, PhByteArray &out) const {
  const int channels = std::max(1, in.channels);
  if (in.sampleRate <= 0)
    return false;
  const uint32_t dataBytes = static_cast<uint32_t>(in.frames * channels * 2);
  out.clear();
  out.reserve(44 + dataBytes);
  putTag(out, "RIFF");
  put32(out, 36 + dataBytes);
  putTag(out, "WAVE");
  putTag(out, "fmt ");
  put32(out, 16); // PCM header
  put16(out, 1);  // PCM
  put16(out, static_cast<uint16_t>(channels));
  put32(out, static_cast<uint32_t>(in.sampleRate));
  put32(out, static_cast<uint32_t>(in.sampleRate * channels * 2));
  put16(out, static_cast<uint16_t>(channels * 2));
  put16(out, 16);
  putTag(out, "data");
  put32(out, dataBytes);
  const size_t header = out.size();
  out.resize(header + dataBytes);
  uint8_t *sample = out.data() + header;
  for (size_t i = 0; i < in.frames * channels; ++i, sample += 2) {
    const float clamped =
        std::clamp(in.samples ? in.samples[i] : 0.0f, -1.0f, 1.0f);
    const auto value = static_cast<uint16_t>(
        static_cast<int16_t>(std::lround(clamped * 32767.0f)));
    sample[0] = static_cast<uint8_t>(value & 0xFF);
    sample[1] = static_cast<uint8_t>(value >> 8);
  }
  return true;
}

PH_REGISTRATION {
  PhType<PhWavCodec>("WavCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhAudioCodecInterface>();
}
