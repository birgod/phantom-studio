#include "core/PhYuvConversion.hpp"

#include "core/PhColorSpace.hpp"
#include "core/PhImageOps.hpp"
#include "simd/PhSimdYuv.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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

// The decoded signal, re-encoded the way the GPU resolve writes an SDR target
// (yuv_resolve.hlsli): through linear light, an HDR one toned down. Per pixel
// in float -- HLG's OOTF and the tone map both look at all three channels, so
// no per-channel table does it -- which is slow next to the decode, but this
// is the path for pixel readers, and only for pictures that are not SDR.
void encodeAsSdr(PhImage &rgba, const PhColorSpace &space) {
  const size_t pixels = static_cast<size_t>(rgba.width()) * rgba.height();
  uint8_t *p = rgba.data();
  for (size_t i = 0; i < pixels; ++i, p += 4) {
    const PhRgbF signal{p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
    const PhRgbF light = phSignalToLinear(signal, space);
    PhRgbF sdr = space.isHdr() ? phToneMapToSdr(light) : light;
    sdr = phLinearToSignal({std::clamp(sdr.r, 0.0f, 1.0f),
                            std::clamp(sdr.g, 0.0f, 1.0f),
                            std::clamp(sdr.b, 0.0f, 1.0f)},
                           {});
    p[0] = static_cast<uint8_t>(std::lround(sdr.r * 255.0f));
    p[1] = static_cast<uint8_t>(std::lround(sdr.g * 255.0f));
    p[2] = static_cast<uint8_t>(std::lround(sdr.b * 255.0f));
  }
}

// Ten-bit samples for a pixel reader, whose RGBA8 keeps eight bits anyway:
// each is rounded to the 8-bit code it stands for -- a quarter at video
// range, where ten bits are eight times four exactly; 255/1023 at full range,
// where the tops differ -- and decoded by the 8-bit paths.
uint8_t eightBitsOf(int code, bool fullRange) {
  const int eight = fullRange ? (code * 255 + 511) / 1023 : (code + 2) >> 2;
  return static_cast<uint8_t>(std::min(eight, 255));
}

// v210 rows through UYVY's kernel, a row at a time.
void decodeV210(const PhImage &source, PhImage &destination) {
  const int width = source.width(), height = source.height();
  const bool fullRange = source.yuvEncoding().fullRange;
  const PhSimdYuvDecode factors = decodeLanesFor(source.yuvEncoding());
  const size_t stride = phImageRowBytes(width, PhPixelFormat::V210);
  const size_t groups = (static_cast<size_t>(width) + 5) / 6;
  std::vector<uint8_t> uyvy(groups * 12); // a group's twelve samples
  const int destinationStride = width * 4;
  for (int y = 0; y < height; ++y) {
    const uint8_t *row = source.data() + static_cast<size_t>(y) * stride;
    for (size_t g = 0; g < groups; ++g)
      for (int word = 0; word < 4; ++word) {
        uint32_t bits;
        std::memcpy(&bits, row + g * 16 + word * 4, 4);
        for (int i = 0; i < 3; ++i) // Cb0 Y0 Cr0 | Y1 Cb1 Y2 | ...: UYVY's
          uyvy[g * 12 + word * 3 + i] =
              eightBitsOf((bits >> (10 * i)) & 0x3ff, fullRange);
      }
    uint8_t *out =
        destination.data() + static_cast<size_t>(y) * destinationStride;
    phSimdUyvyToBgra(uyvy.data(), out, static_cast<size_t>(width), factors);
    libyuv::ARGBToABGR(out, destinationStride, out, destinationStride, width,
                       1);
  }
}

// The YUV decoded to the signal's R'G'B', as RGBA8.
bool decodeYuvImage(const PhImage &source, PhImage &destination) {
  if (!source.isValid() || !phIsYuvFormat(source.format()))
    return false;

  const int width = source.width();
  const int height = source.height();
  destination.resize(width, height, PhPixelFormat::RGBA8);
  if (!destination.isValid())
    return false;

  if (source.format() == PhPixelFormat::V210) {
    decodeV210(source, destination);
    return true;
  }

  if (source.format() == PhPixelFormat::UYVY) {
    // The capture cards' kernel, which writes BGRA; each row is swapped to
    // RGBA while it is still in cache.
    const PhSimdYuvDecode factors = decodeLanesFor(source.yuvEncoding());
    const size_t sourceStride = phImageRowBytes(width, PhPixelFormat::UYVY);
    const int destinationStride = width * 4;
    for (int y = 0; y < height; ++y) {
      uint8_t *row =
          destination.data() + static_cast<size_t>(y) * destinationStride;
      phSimdUyvyToBgra(source.data() + y * sourceStride, row,
                       static_cast<size_t>(width), factors);
      libyuv::ARGBToABGR(row, destinationStride, row, destinationStride, width,
                         1);
    }
    return true;
  }

  // NV12, or P010 brought to eight bits a row at a time.
  const PhPixelFormat format = source.format();
  const bool p010 = format == PhPixelFormat::P010;
  const bool fullRange = source.yuvEncoding().fullRange;
  Tables t;
  buildTables(coefficientsFor(source.yuvEncoding()), t);
  const uint8_t *luma = source.data();
  const uint8_t *chroma = luma + phImagePlaneOffset(width, height, format, 1);
  const size_t chromaSamples =
      static_cast<size_t>(phImagePlaneWidth(width, format, 1)) * 2;
  const size_t lumaStride =
      phImageRowBytes(width, phImagePlaneFormat(format, 0));
  const size_t chromaStride = phImageRowBytes(
      phImagePlaneWidth(width, format, 1), phImagePlaneFormat(format, 1));
  std::vector<uint8_t> lumaEight(p010 ? width : 0);
  std::vector<uint8_t> chromaEight(p010 ? chromaSamples : 0);
  const auto toEight = [fullRange](const uint8_t *row, size_t count,
                                   uint8_t *out) {
    for (size_t i = 0; i < count; ++i) {
      uint16_t sample;
      std::memcpy(&sample, row + i * 2, 2);
      out[i] = eightBitsOf(sample >> 6, fullRange); // ten bits at the top
    }
  };

  for (int y = 0; y < height; ++y) {
    const uint8_t *lumaRow = luma + static_cast<size_t>(y) * lumaStride;
    const uint8_t *chromaRow =
        chroma + static_cast<size_t>(y / 2) * chromaStride;
    if (p010) {
      toEight(lumaRow, width, lumaEight.data());
      toEight(chromaRow, chromaSamples, chromaEight.data());
      lumaRow = lumaEight.data();
      chromaRow = chromaEight.data();
    }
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

} // namespace

PhYuvMatrix phGuessYuvMatrix(int width, int height) {
  return width > 1024 || height >= 600 ? PhYuvMatrix::BT709
                                       : PhYuvMatrix::BT601;
}

bool phConvertYuvImage(const PhImage &source, PhImage &destination) {
  if (!decodeYuvImage(source, destination))
    return false;
  if (const auto &curve = source.lightCurve())
    return PhImageOps::lightCurveToSdr(destination, *curve);
  // An SDR BT.709 signal is what an RGBA8 image already means.
  if (const PhColorSpace space = source.colorSpace(); space != PhColorSpace{})
    encodeAsSdr(destination, space);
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

bool phConvertRgb10a2ToV210(const uint8_t *source, int sourceStride,
                            uint8_t *destination, int destinationStride,
                            int width, int height,
                            const PhYuvEncoding &encoding) {
  // Four bytes a pixel, as BGRA has.
  if (!describesPicture(source, sourceStride, destination, destinationStride,
                        width, height, Layout::Bgra, Layout::V210))
    return false;

  // Ten-bit samples straight from ten-bit channels (0-1023): video range puts
  // luma on 64-940 and chroma on 64-960 around 512, full range spans all of
  // it. In 16.16 fixed point; a pair's chroma is taken from the sum of its two
  // pixels, so its factors carry one more bit.
  const Weights w = weightsFor(encoding.matrix);
  const double luma = encoding.fullRange ? 1.0 : 876.0 / 1023.0;
  const double chroma = encoding.fullRange ? 1.0 : 896.0 / 1023.0;
  const double cb = chroma / (2.0 * (1.0 - w.kb));
  const double cr = chroma / (2.0 * (1.0 - w.kr));
  constexpr double kOne = 65536.0;
  const int lumaBias = (encoding.fullRange ? 0 : 64) * 65536 + 32768;
  const int lumaR = fixedPoint(w.kr * luma, kOne);
  const int lumaG = fixedPoint(w.kg * luma, kOne);
  const int lumaB = fixedPoint(w.kb * luma, kOne);
  const int cbR = fixedPoint(-w.kr * cb, kOne);
  const int cbG = fixedPoint(-w.kg * cb, kOne);
  const int cbB = fixedPoint((1.0 - w.kb) * cb, kOne);
  const int crR = fixedPoint((1.0 - w.kr) * cr, kOne);
  const int crG = fixedPoint(-w.kg * cr, kOne);
  const int crB = fixedPoint(-w.kb * cr, kOne);
  // 0-3 and 1020-1023 are SDI's timing references, never picture.
  const auto sample = [](int64_t fixed, int shift) {
    return static_cast<uint16_t>(std::clamp<int64_t>(fixed >> shift, 4, 1019));
  };

  const size_t groups = (static_cast<size_t>(width) + 5) / 6;
  std::vector<uint16_t> samples(groups * 12);
  const uint16_t blackLuma = encoding.fullRange ? 4 : 64;
  for (size_t i = 0; i < samples.size(); i += 2) {
    samples[i] = 512;
    samples[i + 1] = blackLuma;
  }
  for (int y = 0; y < height; ++y) {
    const uint8_t *row = source + static_cast<size_t>(y) * sourceStride;
    uint16_t *out = samples.data();
    for (int x = 0; x < width; x += 2, out += 4) {
      int r[2], g[2], b[2];
      for (int i = 0; i < 2; ++i) {
        uint32_t word;
        std::memcpy(&word,
                    row + static_cast<size_t>(std::min(x + i, width - 1)) * 4,
                    sizeof(word));
        r[i] = static_cast<int>(word & 0x3ffu);
        g[i] = static_cast<int>((word >> 10) & 0x3ffu);
        b[i] = static_cast<int>((word >> 20) & 0x3ffu);
      }
      const int64_t sr = r[0] + r[1], sg = g[0] + g[1], sb = b[0] + b[1];
      out[0] = sample(
          int64_t{512} * 131072 + 65536 + cbR * sr + cbG * sg + cbB * sb, 17);
      out[1] = sample(lumaBias + int64_t{lumaR} * r[0] + int64_t{lumaG} * g[0] +
                          int64_t{lumaB} * b[0],
                      16);
      out[2] = sample(
          int64_t{512} * 131072 + 65536 + crR * sr + crG * sg + crB * sb, 17);
      out[3] = sample(lumaBias + int64_t{lumaR} * r[1] + int64_t{lumaG} * g[1] +
                          int64_t{lumaB} * b[1],
                      16);
    }
    phSimdPackV210(samples.data(),
                   destination + static_cast<size_t>(y) * destinationStride,
                   groups);
  }
  return true;
}

bool phConvertRgb10a2ToP010(const uint8_t *source, int sourceStride,
                            uint8_t *luma, int lumaStride, uint8_t *chroma,
                            int chromaStride, int width, int height,
                            const PhYuvEncoding &encoding) {
  const int chromaWidth = (width + 1) / 2;
  if (!source || !luma || !chroma || width <= 0 || height <= 0 ||
      sourceStride < static_cast<int64_t>(width) * 4 ||
      lumaStride < static_cast<int64_t>(width) * 2 ||
      chromaStride < static_cast<int64_t>(chromaWidth) * 4)
    return false;

  // As phConvertRgb10a2ToV210 works the samples out, in 16.16 fixed point; a
  // chroma sample is taken from the sum of its block's four pixels, so its
  // factors are read two bits further down.
  const Weights w = weightsFor(encoding.matrix);
  const double lumaSpan10 = encoding.fullRange ? 1.0 : 876.0 / 1023.0;
  const double chromaSpan10 = encoding.fullRange ? 1.0 : 896.0 / 1023.0;
  const double cb = chromaSpan10 / (2.0 * (1.0 - w.kb));
  const double cr = chromaSpan10 / (2.0 * (1.0 - w.kr));
  constexpr double kOne = 65536.0;
  const int64_t lumaBias = (encoding.fullRange ? 0 : 64) * 65536 + 32768;
  const int64_t lumaR = fixedPoint(w.kr * lumaSpan10, kOne);
  const int64_t lumaG = fixedPoint(w.kg * lumaSpan10, kOne);
  const int64_t lumaB = fixedPoint(w.kb * lumaSpan10, kOne);
  const int64_t cbR = fixedPoint(-w.kr * cb, kOne);
  const int64_t cbG = fixedPoint(-w.kg * cb, kOne);
  const int64_t cbB = fixedPoint((1.0 - w.kb) * cb, kOne);
  const int64_t crR = fixedPoint((1.0 - w.kr) * cr, kOne);
  const int64_t crG = fixedPoint(-w.kg * cr, kOne);
  const int64_t crB = fixedPoint(-w.kb * cr, kOne);
  const int64_t chromaBias = int64_t{512} * 262144 + 131072;
  // Ten bits at the top of sixteen.
  const auto store = [](uint8_t *at, int64_t fixed, int shift) {
    const auto sample = static_cast<uint16_t>(
        std::clamp<int64_t>(fixed >> shift, 0, 1023) << 6);
    std::memcpy(at, &sample, sizeof(sample));
  };
  const auto channels = [&](int x, int y, int64_t &r, int64_t &g, int64_t &b) {
    uint32_t word;
    std::memcpy(
        &word,
        source + static_cast<size_t>(std::min(y, height - 1)) * sourceStride +
            static_cast<size_t>(std::min(x, width - 1)) * 4,
        sizeof(word));
    r = word & 0x3ffu;
    g = (word >> 10) & 0x3ffu;
    b = (word >> 20) & 0x3ffu;
  };

  for (int y = 0; y < height; ++y) {
    uint8_t *out = luma + static_cast<size_t>(y) * lumaStride;
    for (int x = 0; x < width; ++x) {
      int64_t r, g, b;
      channels(x, y, r, g, b);
      store(out + static_cast<size_t>(x) * 2,
            lumaBias + lumaR * r + lumaG * g + lumaB * b, 16);
    }
  }
  for (int cy = 0; cy < (height + 1) / 2; ++cy) {
    uint8_t *out = chroma + static_cast<size_t>(cy) * chromaStride;
    for (int cx = 0; cx < chromaWidth; ++cx) {
      int64_t sr = 0, sg = 0, sb = 0;
      for (int i = 0; i < 4; ++i) {
        int64_t r, g, b;
        channels(cx * 2 + (i & 1), cy * 2 + (i >> 1), r, g, b);
        sr += r;
        sg += g;
        sb += b;
      }
      store(out + static_cast<size_t>(cx) * 4,
            chromaBias + cbR * sr + cbG * sg + cbB * sb, 18);
      store(out + static_cast<size_t>(cx) * 4 + 2,
            chromaBias + crR * sr + crG * sg + crB * sb, 18);
    }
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
