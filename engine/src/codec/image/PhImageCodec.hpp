#pragma once

#include <core/PhByteArray.hpp>
#include <core/PhImage.hpp>
#include <reflection/PhApi.hpp>
#include <reflection/PhVariant.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// What a caller may ask of a decoder, which passes over what it does not know:
//
//   "exifOrientation" false  the picture as it lies in the file, not turned to
//                            be seen as it was taken
//   "asStored" true          the numbers in the file, for a caller that knows
//                            what they are in: primaries the file names are not
//                            converted, and whole numbers finer than 8 bits
//                            come as RGBA32F, 0 to 1
using PhImageDecodeParams = std::unordered_map<std::string, PhVariant>;
using PhImageEncodeParams = std::unordered_map<std::string, PhVariant>;

// One of those that are on or off; `otherwise` when nothing is said of it.
inline bool phDecodeOption(const PhImageDecodeParams &params, const char *name,
                           bool otherwise) {
  const auto asked = params.find(name);
  return asked == params.end() ? otherwise : asked->second.toBool();
}

struct PhImageDecodeResult {
  PhByteArray data;
  int width = 0;
  int height = 0;
  int channels = 0;
  // Set by a codec whose pixels are not 8 bits a channel; Unknown is what
  // `channels` says of those that are.
  PhPixelFormat format = PhPixelFormat::Unknown;
  // The light they stand for: a picture for display, unless it says otherwise.
  PhColorSpace colorSpace;
};

// Tightly-packed source pixels handed to an encoder.
struct PhImageEncodeInput {
  const uint8_t *data = nullptr;
  int width = 0;
  int height = 0;
  int channels = 0; // 1, 3 or 4
};

class PH_API PhImageCodecInterface {
public:
  virtual ~PhImageCodecInterface() = default;

  virtual const char *name() const = 0;

  // header: up to 16 leading bytes, ext: lowercase extension without dot
  // (nullable)
  virtual bool canDecode(const uint8_t *header, size_t headerSize,
                         const char *ext) const = 0;

  virtual bool decode(const uint8_t *data, size_t size,
                      PhImageDecodeResult &out,
                      const PhImageDecodeParams &params = {}) const = 0;

  // Encoding is optional; codecs that support it override both. ext is the
  // lowercase extension without dot.
  virtual bool canEncode(const char *ext) const { return false; }

  virtual bool encode(const PhImageEncodeInput &in, PhByteArray &out,
                      const PhImageEncodeParams &params = {}) const {
    return false;
  }

  // Lowercase extensions without the dot of the files it reads. An image
  // texture claims the union of these, and file dialogs offer it.
  virtual const std::vector<std::string> &extensions() const = 0;
};
