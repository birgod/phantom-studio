#pragma once

#include "codec/image/PhImageCodec.hpp"
#include "reflection/PhApi.hpp"

// Reads OpenEXR files with every compression there is, in scan lines or tiles,
// as RGBA16F: linear light on BT.709 primaries, whatever the file's are (left
// on those when asked "asStored"), and colour not scaled by the alpha beside
// it, which the format has it be. Of a file with several parts or layers, the
// first that is a picture; of one with smaller versions of itself, the full
// size. (phEncodeExr writes them.)
class PH_API PhExrCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "exr"; }

  const std::vector<std::string> &extensions() const override;

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhImageDecodeResult &out,
              const PhImageDecodeParams &params = {}) const override;
};
