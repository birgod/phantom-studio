#pragma once

#include "codec/audio/PhAudioCodec.hpp"
#include "reflection/PhApi.hpp"

// RIFF WAVE. Reads 8/16/24/32-bit PCM and 32/64-bit float, plain or
// WAVE_FORMAT_EXTENSIBLE; writes 16-bit PCM, which is what speech services
// take.
class PH_API PhWavCodec : public PhAudioCodecInterface {
public:
  const char *name() const override { return "wav"; }

  const std::vector<std::string> &extensions() const override;

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhAudioDecodeResult &out,
              std::string *error = nullptr) const override;

  bool canEncode(const char *ext) const override;

  bool encode(const PhAudioEncodeInput &in, PhByteArray &out) const override;
};
