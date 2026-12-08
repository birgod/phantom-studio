#include "core/PhYuvConversion.hpp"

#include "simd/PhSimdYuv.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>

namespace {

// The bytes of a row of `width` pixels, in the layouts these convert.
enum class Layout { Bgra, Uyvy, V210 };

int64_t rowBytesOf(Layout layout, int width) {
  switch (layout) {
  case Layout::Uyvy: // two pixels share four bytes
    return (static_cast<int64_t>(width) + 1) / 2 * 4;
  case Layout::V210: // six share sixteen
    return (static_cast<int64_t>(width) + 5) / 6 * 16;
  case Layout::Bgra:
    break;
  }
  return static_cast<int64_t>(width) * 4;
}

bool describesPicture(const uint8_t *source, int sourceStride,
                      const uint8_t *destination, int destinationStride,
                      int width, int height, Layout sourceLayout,
                      Layout destinationLayout) {
  return source && destination && width > 0 && height > 0 &&
         sourceStride >= rowBytesOf(sourceLayout, width) &&
         destinationStride >= rowBytesOf(destinationLayout, width);
}

// The conversions are written out rather than handed to libyuv: its SIMD
// tables keep the blue coefficient inside 8 bits, which for BT.709 and
// BT.2020 clamps it and leaves saturated blue 12-16 steps short. These are
// the coefficients the GPU resolve uses.

// Luma weights of red and blue; green's is what is left.
struct Weights {
  double kr, kg, kb;
};

Weights weightsFor(PhYuvMatrix matrix) {
  double kr = 0.2126, kb = 0.0722; // BT.709
  if (matrix == PhYuvMatrix::BT601)
    kr = 0.299, kb = 0.114;
  else if (matrix == PhYuvMatrix::BT2020)
    kr = 0.2627, kb = 0.0593;
  return {kr, 1.0 - kr - kb, kb};
}

// Video range spreads luma over 219 steps from 16 and chroma over 224.
double lumaSpan(const PhYuvEncoding &encoding) {
  return encoding.fullRange ? 1.0 : 219.0 / 255.0;
}
double chromaSpan(const PhYuvEncoding &encoding) {
  return encoding.fullRange ? 1.0 : 224.0 / 255.0;
}
int lumaOffsetOf(const PhYuvEncoding &encoding) {
  return encoding.fullRange ? 0 : 16;
}

int fixedPoint(double value, double one) {
  return static_cast<int>(value * one + (value < 0 ? -0.5 : 0.5));
}
int16_t fixedPoint16(double value, double one) {
  return static_cast<int16_t>(fixedPoint(value, one));
}

// Y'CbCr -> RGB, range scaling folded in: multiples of the samples less
// their offsets (luma's 16 or 0, chroma's 128).
struct DecodeFactors {
  double luma;
  double redFromCr;
  double greenFromCb; // subtracted
  double greenFromCr; // subtracted
  double blueFromCb;
};

DecodeFactors decodeFactorsFor(const PhYuvEncoding &encoding) {
  const Weights w = weightsFor(encoding.matrix);
  const double chroma = 1.0 / chromaSpan(encoding);
  return {1.0 / lumaSpan(encoding), 2.0 * (1.0 - w.kr) * chroma,
          2.0 * w.kb * (1.0 - w.kb) / w.kg * chroma,
          2.0 * w.kr * (1.0 - w.kr) / w.kg * chroma,
          2.0 * (1.0 - w.kb) * chroma};
}

// The kernels' 16-bit lanes: luma << 7 times luma * 2^14, and chroma << 8
// times a factor * 2^13, each keep 5 fractional bits. The largest factor,
// BT.2020's blue at video range, is 2.14: 17546 at that scale.
PhSimdYuvDecode decodeLanesFor(const PhYuvEncoding &encoding) {
  const DecodeFactors f = decodeFactorsFor(encoding);
  return {static_cast<int16_t>(lumaOffsetOf(encoding)),
          fixedPoint16(f.luma, 16384.0),
          fixedPoint16(f.redFromCr, 8192.0),
          fixedPoint16(-f.greenFromCb, 8192.0),
          fixedPoint16(-f.greenFromCr, 8192.0),
          fixedPoint16(f.blueFromCb, 8192.0)};
}

// RGB -> Y'CbCr: Y = kr R + kg G + kb B, Cb = (B - Y) / 2(1 - kb) and
// Cr = (R - Y) / 2(1 - kr), each scaled to its range; the kernels add the
// offsets. A channel << 7 times a factor * 2^15 keeps 6 fractional bits, and
// so does a pair's sum << 6, the sum being twice the pair's average. No
// factor reaches 1.
//
// Ten-bit samples are the same sums read with 4 fractional bits: video
// range's 16..235 is 64..940, four times over. Full range is not: its top is
// 1023, not 4 * 255, so its spans grow by 1023/1020.
PhSimdYuvEncode encodeLanesFor(const PhYuvEncoding &encoding,
                               bool tenBit = false) {
  const Weights w = weightsFor(encoding.matrix);
  const double depth = tenBit && encoding.fullRange ? 1023.0 / 1020.0 : 1.0;
  const double luma = lumaSpan(encoding) * depth;
  const double cb = chromaSpan(encoding) * depth / (2.0 * (1.0 - w.kb));
  const double cr = chromaSpan(encoding) * depth / (2.0 * (1.0 - w.kr));
  constexpr double kOne = 32768.0;
  return {static_cast<int16_t>(lumaOffsetOf(encoding) * 64),
          fixedPoint16(w.kr * luma, kOne),
          fixedPoint16(w.kg * luma, kOne),
          fixedPoint16(w.kb * luma, kOne),
          fixedPoint16(-w.kr * cb, kOne),
          fixedPoint16(-w.kg * cb, kOne),
          fixedPoint16((1.0 - w.kb) * cb, kOne),
          fixedPoint16((1.0 - w.kr) * cr, kOne),
          fixedPoint16(-w.kg * cr, kOne),
          fixedPoint16(-w.kb * cr, kOne)};
}

// The decode in 16.16 fixed point, for NV12 images.
struct Coefficients {
  int lumaOffset;
  int luma;
  int redFromCr;
  int greenFromCb;
  int greenFromCr;
  int blueFromCb;
};

Coefficients coefficientsFor(const PhYuvEncoding &encoding) {
  const DecodeFactors f = decodeFactorsFor(encoding);
  constexpr double kOne = 65536.0;
  return {lumaOffsetOf(encoding),          fixedPoint(f.luma, kOne),
          fixedPoint(f.redFromCr, kOne),   fixedPoint(f.greenFromCb, kOne),
          fixedPoint(f.greenFromCr, kOne), fixedPoint(f.blueFromCb, kOne)};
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

PhYuvMatrix phGuessYuvMatrix(int width, int height) {
  return width > 1024 || height >= 600 ? PhYuvMatrix::BT709
                                       : PhYuvMatrix::BT601;
}

bool phConvertYuvImage(const PhImage &source, PhImage &destination) {
  if (!source.isValid() || !phIsYuvFormat(source.format()))
    return false;

  const int width = source.width();
  const int height = source.height();
  destination.resize(width, height, PhPixelFormat::RGBA8);
  if (!destination.isValid())
    return false;

  if (source.format() == PhPixelFormat::UYVY) {
    // The capture cards' kernel, which writes BGRA; each row is swapped to
    // RGBA while it is still in cache.
    const PhSimdYuvDecode factors = decodeLanesFor(source.yuvEncoding());
    const size_t sourceStride = phImageRowBytes(width, PhPixelFormat::UYVY);
    const int destinationStride = width * 4;
    for (int y = 0; y < height; ++y) {
      uint8_t *row = destination.data() +
                     static_cast<size_t>(y) * destinationStride;
      phSimdUyvyToBgra(source.data() + y * sourceStride, row,
                       static_cast<size_t>(width), factors);
      libyuv::ARGBToABGR(row, destinationStride, row, destinationStride, width,
                         1);
    }
    return true;
  }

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
                         int height, const PhYuvEncoding &encoding) {
  if (!describesPicture(source, sourceStride, destination, destinationStride,
                        width, height, Layout::Uyvy, Layout::Bgra))
    return false;
  const PhSimdYuvDecode factors = decodeLanesFor(encoding);
  for (int y = 0; y < height; ++y)
    phSimdUyvyToBgra(source + static_cast<size_t>(y) * sourceStride,
                     destination + static_cast<size_t>(y) * destinationStride,
                     static_cast<size_t>(width), factors);
  return true;
}

bool phConvertBgraToUyvy(const uint8_t *source, int sourceStride,
                         uint8_t *destination, int destinationStride, int width,
                         int height, const PhYuvEncoding &encoding) {
  if (!describesPicture(source, sourceStride, destination, destinationStride,
                        width, height, Layout::Bgra, Layout::Uyvy))
    return false;
  const PhSimdYuvEncode factors = encodeLanesFor(encoding);
  for (int y = 0; y < height; ++y)
    phSimdBgraToUyvy(source + static_cast<size_t>(y) * sourceStride,
                     destination + static_cast<size_t>(y) * destinationStride,
                     static_cast<size_t>(width), factors);
  return true;
}

bool phConvertBgraToV210(const uint8_t *source, int sourceStride,
                         uint8_t *destination, int destinationStride, int width,
                         int height, const PhYuvEncoding &encoding) {
  if (!describesPicture(source, sourceStride, destination, destinationStride,
                        width, height, Layout::Bgra, Layout::V210))
    return false;
  const PhSimdYuvEncode factors = encodeLanesFor(encoding, true);
  // A row's samples, whole groups of six pixels: those past the picture
  // are black, and stay so while the kernel rewrites the ones before.
  const size_t groups = (static_cast<size_t>(width) + 5) / 6;
  std::vector<uint16_t> samples(groups * 12);
  const uint16_t blackLuma = encoding.fullRange ? 0 : 64;
  for (size_t sample = 0; sample < samples.size(); sample += 2) {
    samples[sample] = 512;
    samples[sample + 1] = blackLuma;
  }
  for (int y = 0; y < height; ++y) {
    phSimdBgraToUyvy10(source + static_cast<size_t>(y) * sourceStride,
                       samples.data(), static_cast<size_t>(width), factors);
    phSimdPackV210(samples.data(),
                   destination + static_cast<size_t>(y) * destinationStride,
                   groups);
  }
  return true;
}

bool phConvertArgbToBgra(const uint8_t *source, int sourceStride,
                         uint8_t *destination, int destinationStride, int width,
                         int height) {
  // libyuv names a 32-bit format by the word it makes on a little-endian
  // CPU, so its "BGRA" is A, R, G, B in memory and its "ARGB" is our BGRA.
  return describesPicture(source, sourceStride, destination, destinationStride,
                          width, height, Layout::Bgra, Layout::Bgra) &&
         libyuv::BGRAToARGB(source, sourceStride, destination,
                            destinationStride, width, height) == 0;
}
