#include "core/PhYuvConversion.hpp"

#include <algorithm>
#include <cstdint>

#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>

namespace {

// libyuv names a 32-bit format by the word it makes on a little-endian CPU,
// so its "ARGB" is B, G, R, A in memory (our BGRA) and its "BGRA" is A, R,
// G, B (DeckLink's ARGB). Its UYVY is ours.
bool describesPicture(const uint8_t *source, int sourceStride,
                      const uint8_t *destination, int destinationStride,
                      int width, int height, int sourceBytesPerPixel,
                      int destinationBytesPerPixel) {
  // UYVY's two pixels share four bytes, so a row is 2 per pixel, rounded up
  // to the pair.
  const auto rowBytes = [width](int bytesPerPixel) {
    return bytesPerPixel == 2 ? (static_cast<int64_t>(width) + 1) / 2 * 4
                              : static_cast<int64_t>(width) * bytesPerPixel;
  };
  return source && destination && width > 0 && height > 0 &&
         sourceStride >= rowBytes(sourceBytesPerPixel) &&
         destinationStride >= rowBytes(destinationBytesPerPixel);
}

// Y'CbCr -> RGB in 16.16 fixed point, range scaling folded in. Written out
// rather than handed to libyuv: its SIMD tables keep the blue coefficient
// inside 8 bits, which for BT.709 and BT.2020 clamps it and leaves saturated
// blue 12-16 steps short. These are the coefficients the GPU resolve uses.
struct Coefficients {
  int lumaOffset;
  int luma;
  int redFromCr;
  int greenFromCb;
  int greenFromCr;
  int blueFromCb;
};

Coefficients coefficientsFor(const PhYuvEncoding &encoding) {
  double kr = 0.2126, kb = 0.0722; // BT.709
  if (encoding.matrix == PhYuvMatrix::BT601)
    kr = 0.299, kb = 0.114;
  else if (encoding.matrix == PhYuvMatrix::BT2020)
    kr = 0.2627, kb = 0.0593;
  const double kg = 1.0 - kr - kb;

  // Video range spreads luma over 219 steps from 16 and chroma over 224.
  const double lumaScale = encoding.fullRange ? 1.0 : 255.0 / 219.0;
  const double chromaScale = encoding.fullRange ? 1.0 : 255.0 / 224.0;
  auto fixed = [](double value) {
    return static_cast<int>(value * 65536.0 + (value < 0 ? -0.5 : 0.5));
  };

  Coefficients c{};
  c.lumaOffset = encoding.fullRange ? 0 : 16;
  c.luma = fixed(lumaScale);
  c.redFromCr = fixed(2.0 * (1.0 - kr) * chromaScale);
  c.greenFromCb = fixed(2.0 * kb * (1.0 - kb) / kg * chromaScale);
  c.greenFromCr = fixed(2.0 * kr * (1.0 - kr) / kg * chromaScale);
  c.blueFromCb = fixed(2.0 * (1.0 - kb) * chromaScale);
  return c;
}

// Each term of the conversion depends on one 8-bit sample, so it is looked up
// rather than multiplied: a UHD frame is 8 million pixels, and the CPU path is
// what a graph node reading video frames pays every frame.
struct Tables {
  int luma[256];    // scaled luma, rounding bias included
  int red[256];     // red's share of Cr
  int greenCb[256]; // green's share of Cb (negative)
  int greenCr[256]; // green's share of Cr (negative)
  int blue[256];    // blue's share of Cb
};

void buildTables(const Coefficients &c, Tables &t) {
  for (int v = 0; v < 256; ++v) {
    t.luma[v] = (v - c.lumaOffset) * c.luma + 32768;
    t.red[v] = c.redFromCr * (v - 128);
    t.greenCb[v] = -c.greenFromCb * (v - 128);
    t.greenCr[v] = -c.greenFromCr * (v - 128);
    t.blue[v] = c.blueFromCb * (v - 128);
  }
}

inline uint8_t toByte(int fixed16) {
  return static_cast<uint8_t>(std::clamp(fixed16 >> 16, 0, 255));
}

inline void writePixel(uint8_t *out, int luma, int red, int green, int blue) {
  out[0] = toByte(luma + red);
  out[1] = toByte(luma + green);
  out[2] = toByte(luma + blue);
  out[3] = 255;
}

} // namespace

bool phConvertYuvImage(const PhImage &source, PhImage &destination) {
  if (!source.isValid() || source.format() != PhPixelFormat::NV12)
    return false;

  const int width = source.width();
  const int height = source.height();
  destination.resize(width, height, PhPixelFormat::RGBA8);
  if (!destination.isValid())
    return false;

  Tables t;
  buildTables(coefficientsFor(source.yuvEncoding()), t);
  const uint8_t *luma = source.data();
  const uint8_t *chroma =
      luma + phImagePlaneOffset(width, height, PhPixelFormat::NV12, 1);
  const size_t chromaStride =
      static_cast<size_t>(phImagePlaneWidth(width, PhPixelFormat::NV12, 1)) * 2;

  for (int y = 0; y < height; ++y) {
    const uint8_t *lumaRow = luma + static_cast<size_t>(y) * width;
    const uint8_t *chromaRow =
        chroma + static_cast<size_t>(y / 2) * chromaStride;
    uint8_t *out = destination.data() + static_cast<size_t>(y) * width * 4;
    // One chroma sample covers two pixels of the row.
    int x = 0;
    for (; x + 1 < width; x += 2, out += 8) {
      const int cb = chromaRow[x];
      const int cr = chromaRow[x + 1];
      const int red = t.red[cr];
      const int green = t.greenCb[cb] + t.greenCr[cr];
      const int blue = t.blue[cb];
      writePixel(out, t.luma[lumaRow[x]], red, green, blue);
      writePixel(out + 4, t.luma[lumaRow[x + 1]], red, green, blue);
    }
    if (x < width) {
      const int cb = chromaRow[x];
      const int cr = chromaRow[x + 1];
      writePixel(out, t.luma[lumaRow[x]], t.red[cr],
                 t.greenCb[cb] + t.greenCr[cr], t.blue[cb]);
    }
  }
  return true;
}

bool phConvertUyvyToBgra(const uint8_t *source, int sourceStride,
                         uint8_t *destination, int destinationStride, int width,
                         int height) {
  return describesPicture(source, sourceStride, destination, destinationStride,
                          width, height, 2, 4) &&
         libyuv::UYVYToARGB(source, sourceStride, destination,
                            destinationStride, width, height) == 0;
}

bool phConvertBgraToUyvy(const uint8_t *source, int sourceStride,
                         uint8_t *destination, int destinationStride, int width,
                         int height) {
  return describesPicture(source, sourceStride, destination, destinationStride,
                          width, height, 4, 2) &&
         libyuv::ARGBToUYVY(source, sourceStride, destination,
                            destinationStride, width, height) == 0;
}

bool phConvertArgbToBgra(const uint8_t *source, int sourceStride,
                         uint8_t *destination, int destinationStride, int width,
                         int height) {
  return describesPicture(source, sourceStride, destination, destinationStride,
                          width, height, 4, 4) &&
         libyuv::BGRAToARGB(source, sourceStride, destination,
                            destinationStride, width, height) == 0;
}
