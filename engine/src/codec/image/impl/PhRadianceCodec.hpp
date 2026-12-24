#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

// Reads Radiance pictures (.hdr, .pic) as RGBA16F: linear light on BT.709
// primaries. The brightness is the one in the pixels, as other programs show
// it; an exposure noted beside them is not taken back out.
class PH_API PhRadianceCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "radiance"; }

  const std::vector<std::string> &extensions() const override;

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhImageDecodeResult &out,
              const PhImageDecodeParams &params = {}) const override;
};
