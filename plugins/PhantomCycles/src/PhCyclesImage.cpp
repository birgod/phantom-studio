#include "PhCyclesImage.hpp"

#include <math/PhHalf.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include <util/image_metadata.h>

PhCyclesImage::PhCyclesImage(
    std::shared_ptr<const PhSceneShot::Picture> picture, Is is)
    : _picture(std::move(picture)), _is(is) {}

bool PhCyclesImage::load_metadata(ccl::ImageMetaData &metadata,
                                  const ccl::ImageLoaderParams & /*params*/,
                                  ccl::Progress & /*progress*/) {
  metadata.width = _picture->width;
  metadata.height = _picture->height;
  metadata.channels = 4;
  metadata.type = _picture->isLight || _is == Is::Color
                      ? ccl::IMAGE_DATA_TYPE_HALF4
                      : ccl::IMAGE_DATA_TYPE_BYTE4;
  // The colours are there where the picture is see-through, too.
  metadata.is_channel_packed = true;
  return _picture->width > 0 && _picture->height > 0;
}

// Rows from the top, as the texture coordinates count.
bool PhCyclesImage::load_pixels(const ccl::ImageMetaData & /*metadata*/,
                                void *pixels) {
  const std::vector<uint8_t> &from = _picture->pixels;
  const size_t count = size_t(_picture->width) * size_t(_picture->height);
  if (from.size() < count * (_picture->isLight ? 8 : 4))
    return false;
  if (!_picture->isLight && _is == Is::Color) {
    std::array<uint16_t, 256> light{}, share{};
    for (size_t i = 0; i < 256; ++i) {
      light[i] = phFloatToHalf(std::pow(float(i) / 255.0f, 2.2f));
      share[i] = phFloatToHalf(float(i) / 255.0f);
    }
    auto *to = static_cast<uint16_t *>(pixels);
    for (size_t i = 0; i < count * 4; i += 4) {
      for (size_t k = 0; k < 3; ++k)
        to[i + k] = light[from[i + k]];
      to[i + 3] = share[from[i + 3]];
    }
    return true;
  }
  std::memcpy(pixels, from.data(), count * (_picture->isLight ? 8 : 4));
  if (_is == Is::Normals && !_picture->isLight) {
    auto *to = static_cast<uint8_t *>(pixels);
    for (size_t i = 0; i < count * 4; i += 4) {
      if (to[i + 2] != 0)
        continue;
      const float x = float(to[i]) / 127.5f - 1.0f;
      const float y = float(to[i + 1]) / 127.5f - 1.0f;
      const float z = std::sqrt(std::max(1.0f - x * x - y * y, 0.0f));
      to[i + 2] = static_cast<uint8_t>(std::lround((z + 1.0f) * 127.5f));
    }
  }
  return true;
}

bool PhCyclesImage::equals(const ccl::ImageLoader &other) const {
  const auto *image = dynamic_cast<const PhCyclesImage *>(&other);
  return image && image->_picture == _picture && image->_is == _is;
}
