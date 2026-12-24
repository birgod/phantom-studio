#include "codec/image/impl/PhGifCodec.hpp"

#include "codec/image/impl/PhGifReader.hpp"
#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"

#include <cstring>

const std::vector<std::string> &PhGifCodec::extensions() const {
  static const std::vector<std::string> extensions = {"gif"};
  return extensions;
}

bool PhGifCodec::canDecode(const uint8_t *header, size_t headerSize,
                           const char *ext) const {
  return (header && headerSize >= 4 && std::memcmp(header, "GIF8", 4) == 0) ||
         (ext && PhString::equalsIgnoreCase(ext, "gif"));
}

bool PhGifCodec::decode(const uint8_t *data, size_t size,
                        PhImageDecodeResult &out,
                        const PhImageDecodeParams & /*params*/) const {
  PhGifReader gif;
  if (!data || !gif.open({data, data + size}))
    return false;
  out.width = gif.width();
  out.height = gif.height();
  out.channels = 4;
  out.data = PhByteArray(static_cast<size_t>(out.width) * out.height * 4);
  return gif.read(out.data.data());
}

PH_REGISTRATION {
  PhType<PhGifCodec>("GifCodec")
      .module("Codec")
      .constructor<>()
      .base<PhImageCodecInterface>();
}
