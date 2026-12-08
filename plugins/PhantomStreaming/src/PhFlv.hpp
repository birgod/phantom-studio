#pragma once

#include <cstdint>
#include <vector>

// The FLV tag bodies RTMP carries as audio (8) and video (9) messages: AVC
// (codec 7) and AAC (sound format 10) only, which is what every RTMP server
// and client agrees on.
namespace phflv {

// Video: frame type + codec, packet type (0 config, 1 NAL units), CTS in ms.
inline std::vector<uint8_t> video(bool keyframe, bool config, int32_t ctsMs,
                                  const uint8_t *data, size_t size) {
  std::vector<uint8_t> out;
  out.reserve(size + 5);
  out.push_back(static_cast<uint8_t>((keyframe ? 0x10 : 0x20) | 0x07));
  out.push_back(config ? 0 : 1);
  out.push_back(static_cast<uint8_t>(ctsMs >> 16));
  out.push_back(static_cast<uint8_t>(ctsMs >> 8));
  out.push_back(static_cast<uint8_t>(ctsMs));
  out.insert(out.end(), data, data + size);
  return out;
}

// Audio: AAC, 44 kHz/16-bit/stereo flags (fixed for AAC), packet type.
inline std::vector<uint8_t> audio(bool config, const uint8_t *data,
                                  size_t size) {
  std::vector<uint8_t> out;
  out.reserve(size + 2);
  out.push_back(0xaf);
  out.push_back(config ? 0 : 1);
  out.insert(out.end(), data, data + size);
  return out;
}

} // namespace phflv
