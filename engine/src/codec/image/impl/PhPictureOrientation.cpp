#include "codec/image/impl/PhPictureOrientation.hpp"

#include <cstdint>
#include <cstring>
#include <utility>

void phOrientPicture(PhImageDecodeResult &image, int orientation) {
  if (orientation <= 1 || orientation > 8)
    return;
  const int w = image.width, h = image.height;
  // Bytes a pixel.
  const int c = image.format == PhPixelFormat::Unknown
                    ? image.channels
                    : phBytesPerPixel(image.format);
  const bool swaps = orientation >= 5;
  const int outW = swaps ? h : w, outH = swaps ? w : h;
  PhByteArray turned(image.data.size());
  for (int y = 0; y < outH; ++y)
    for (int x = 0; x < outW; ++x) {
      int sx = x, sy = y;
      switch (orientation) {
      case 2:
        sx = w - 1 - x;
        break; // mirrored
      case 3:
        sx = w - 1 - x;
        sy = h - 1 - y;
        break; // half a turn
      case 4:
        sy = h - 1 - y;
        break; // mirrored upside down
      case 5:
        sx = y;
        sy = x;
        break; // transposed
      case 6:
        sx = y;
        sy = h - 1 - x;
        break; // a quarter clockwise
      case 7:
        sx = w - 1 - y;
        sy = h - 1 - x;
        break; // transversed
      case 8:
        sx = w - 1 - y;
        sy = x;
        break; // a quarter anticlockwise
      default:
        break;
      }
      std::memcpy(turned.data() + (size_t(y) * outW + x) * c,
                  image.data.data() + (size_t(sy) * w + sx) * c, size_t(c));
    }
  image.data = std::move(turned);
  image.width = outW;
  image.height = outH;
}
