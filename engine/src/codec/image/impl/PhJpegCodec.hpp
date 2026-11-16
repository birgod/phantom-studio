#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

class PH_API PhJpegCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "jpeg"; }

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhImageDecodeResult &out,
              const PhImageDecodeParams &params = {}) const override;

  bool canEncode(const char *ext) const override;

  bool encode(const PhImageEncodeInput &in, PhByteArray &out,
              const PhImageEncodeParams &params = {}) const override;
};
