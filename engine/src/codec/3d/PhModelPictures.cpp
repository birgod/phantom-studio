#include "codec/3d/PhModelPictures.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"

#include <algorithm>
#include <utility>

bool phDecodeModelImage(const uint8_t *data, size_t size,
                        PhImageDecodeResult &out) {
  if (size == 0)
    return false;
  constexpr size_t kHeaderBytes = 16;
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(data, std::min(size, kHeaderBytes), nullptr);
  });
  return codec && codec->decode(data, size, out);
}

bool phDecodeModelPicture(Ph3dDecodeTexture &texture) {
  if (texture.encoded.size() == 0)
    return true;
  PhImageDecodeResult pixels;
  if (!phDecodeModelImage(texture.encoded.data(), texture.encoded.size(),
                          pixels))
    return false;
  texture.width = pixels.width;
  texture.height = pixels.height;
  texture.channels = pixels.channels;
  texture.data = std::move(pixels.data);
  texture.encoded = PhByteArray();
  return true;
}

std::shared_ptr<PhImage> phTakePixels(Ph3dDecodeTexture &texture) {
  const PhPixelFormat format = texture.channels == 1   ? PhPixelFormat::R8
                               : texture.channels == 3 ? PhPixelFormat::RGB8
                               : texture.channels == 4 ? PhPixelFormat::RGBA8
                                                       : PhPixelFormat::Unknown;
  const size_t size = phImageByteSize(texture.width, texture.height, format);
  if (size == 0 || texture.data.size() < size)
    return nullptr;
  // Moved from only it would hold nothing, not even no bytes.
  return std::make_shared<PhImage>(std::exchange(texture.data, PhByteArray()),
                                   texture.width, texture.height, format);
}
