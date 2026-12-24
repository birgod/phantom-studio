#include "codec/image/impl/PhWebpCodec.hpp"

#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"

#include <cstring>
#include <memory>

#include <webp/decode.h>
#include <webp/demux.h>

const std::vector<std::string> &PhWebpCodec::extensions() const {
  static const std::vector<std::string> extensions = {"webp"};
  return extensions;
}

bool PhWebpCodec::canDecode(const uint8_t *header, size_t headerSize,
                            const char *ext) const {
  return (header && headerSize >= 12 && std::memcmp(header, "RIFF", 4) == 0 &&
          std::memcmp(header + 8, "WEBP", 4) == 0) ||
         (ext && PhString::equalsIgnoreCase(ext, "webp"));
}

bool PhWebpCodec::decode(const uint8_t *data, size_t size,
                         PhImageDecodeResult &out,
                         const PhImageDecodeParams & /*params*/) const {
  WebPBitstreamFeatures features;
  if (!data || WebPGetFeatures(data, size, &features) != VP8_STATUS_OK)
    return false;
  out.width = features.width;
  out.height = features.height;
  out.channels = features.has_alpha || features.has_animation ? 4 : 3;
  const size_t stride = static_cast<size_t>(out.width) * out.channels;
  out.data = PhByteArray(stride * out.height);
  uint8_t *pixels = out.data.data();

  if (features.has_animation) {
    const WebPData file{data, size};
    const std::unique_ptr<WebPAnimDecoder, void (*)(WebPAnimDecoder *)> movie(
        WebPAnimDecoderNew(&file, nullptr), WebPAnimDecoderDelete);
    uint8_t *first = nullptr;
    int time = 0;
    if (!movie || !WebPAnimDecoderGetNext(movie.get(), &first, &time))
      return false;
    std::memcpy(pixels, first, out.data.size());
    return true;
  }
  const auto read = out.channels == 4 ? WebPDecodeRGBAInto : WebPDecodeRGBInto;
  return read(data, size, pixels, out.data.size(), static_cast<int>(stride)) !=
         nullptr;
}

PH_REGISTRATION {
  PhType<PhWebpCodec>("WebpCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>();
}
