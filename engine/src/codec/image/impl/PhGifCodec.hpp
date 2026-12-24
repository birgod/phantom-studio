#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

// The first picture of a GIF. One that moves is a movie (PhMediaDecoder).
class PH_API PhGifCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "gif"; }

  const std::vector<std::string> &extensions() const override;

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhImageDecodeResult &out,
              const PhImageDecodeParams &params = {}) const override;
};
