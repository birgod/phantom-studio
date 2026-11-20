#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

struct OpusEncoder;
struct OpusDecoder;

// libopus at WebRTC's terms: 48 kHz, 20 ms frames. The plugin carries its own
// because browsers speak nothing else and Media Foundation has no Opus.

class PhWebRtcOpusEncoder {
public:
  static constexpr int kSampleRate = 48000;
  static constexpr int kFrameSamples = 960; // 20 ms

  ~PhWebRtcOpusEncoder();

  bool open(int channels, int bitrate);
  void close();
  bool isOpen() const { return _encoder != nullptr; }
  int channels() const { return _channels; }

  // Interleaved float at 48 kHz. Every complete 20 ms frame is encoded and
  // handed to `packet` with its first sample's position in the stream.
  using PacketFn =
      std::function<void(const uint8_t *data, size_t size, int64_t sample)>;
  void push(const float *interleaved, int frames, const PacketFn &packet);

private:
  OpusEncoder *_encoder = nullptr;
  int _channels = 0;
  std::vector<float> _pending;
  int64_t _position = 0;
  std::vector<uint8_t> _packet;
};

class PhWebRtcOpusDecoder {
public:
  static constexpr int kSampleRate = 48000;

  ~PhWebRtcOpusDecoder();

  bool open(int channels);
  void close();
  int channels() const { return _channels; }

  // One packet into interleaved float at 48 kHz (replacing `out`). Returns the
  // frames decoded, 0 on a corrupt packet.
  int decode(const uint8_t *data, size_t size, std::vector<float> &out);

private:
  OpusDecoder *_decoder = nullptr;
  int _channels = 0;
};
