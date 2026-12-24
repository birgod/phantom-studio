#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

// A WebP, lossy or lossless; the first picture of one that moves.
class PH_API PhWebpCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "webp"; }

  const std::vector<std::string> &extensions() const override;

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhImageDecodeResult &out,
              const PhImageDecodeParams &params = {}) const override;
};
