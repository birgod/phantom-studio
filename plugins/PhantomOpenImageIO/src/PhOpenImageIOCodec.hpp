#pragma once

#include <codec/image/PhImageCodec.hpp>

// Picture formats through OpenImageIO: the ones no codec of the engine's reads.
// It is asked after those (PhMeta::Priority), so a picture under a wrong name
// still goes to the engine's own.
//
// Whole numbers become 8 bits a channel, floats linear light (RGBA16F) as an
// EXR is. Colour is never scaled by the alpha beside it, whatever the file
// does. Of a file with several pictures, the first. Turned as its Orientation
// says, unless the decode parameter "exifOrientation" is false. With
// "asStored", whole numbers of more than 8 bits keep them (RGBA32F).
class PhOpenImageIOCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "openimageio"; }

  const std::vector<std::string> &extensions() const override;

  bool canDecode(const uint8_t *header, size_t headerSize,
                 const char *ext) const override;

  bool decode(const uint8_t *data, size_t size, PhImageDecodeResult &out,
              const PhImageDecodeParams &params = {}) const override;
};
