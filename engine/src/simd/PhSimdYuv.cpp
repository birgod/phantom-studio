// Compiled once for each instruction set (Highway's foreach_target includes
// this file again for each); what is outside HWY_NAMESPACE is compiled once.
#include "simd/PhSimdYuv.hpp"

#include "simd/PhSimd.hpp"
#include "simd/PhSimdTargets.hpp"

#include <algorithm>

#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "simd/PhSimdYuv.cpp"
#include <hwy/foreach_target.h> // before highway.h
#include <hwy/highway.h>

#ifndef PH_SIMD_YUV_PLAIN
#define PH_SIMD_YUV_PLAIN
namespace {

// The definition, in the kernels' own arithmetic: a 16-bit multiply that
// keeps the high half of the product (rounding down), and shifts that keep
// the sign. No sum leaves a 16-bit lane, so the order of the additions does
// not matter.
inline int mulHigh(int a, int b) { return (a * b) >> 16; }
inline uint8_t byteOf(int value) {
  return static_cast<uint8_t>(std::clamp(value, 0, 255));
}

void uyvyToBgraPlain(const uint8_t *uyvy, uint8_t *bgra, size_t pixels,
                     const PhSimdYuvDecode &f) {
  for (size_t x = 0; x < pixels; x += 2, uyvy += 4, bgra += 8) {
    // Chroma << 8 and luma << 7 land the products with 5 fractional bits.
    const int cb = (uyvy[0] - 128) * 256;
    const int cr = (uyvy[2] - 128) * 256;
    const int red = mulHigh(cr, f.red);
    const int green = mulHigh(cb, f.greenCb) + mulHigh(cr, f.greenCr);
    const int blue = mulHigh(cb, f.blue);
    const auto pixel = [&](uint8_t *out, int y) {
      const int luma = mulHigh((y - f.lumaOffset) * 128, f.luma) + 16;
      out[0] = byteOf((luma + blue) >> 5);
      out[1] = byteOf((luma + green) >> 5);
      out[2] = byteOf((luma + red) >> 5);
      out[3] = 255;
    };
    pixel(bgra, uyvy[1]);
    if (x + 1 < pixels)
      pixel(bgra + 4, uyvy[3]);
  }
}

void bgraToUyvyPlain(const uint8_t *bgra, uint8_t *uyvy, size_t pixels,
                     const PhSimdYuvEncode &f) {
  // A channel << 7, and a pair's sum << 6, land with 6 fractional bits.
  const auto luma = [&f](const uint8_t *pixel) {
    return byteOf((mulHigh(pixel[2] * 128, f.lumaR) +
                   mulHigh(pixel[1] * 128, f.lumaG) +
                   mulHigh(pixel[0] * 128, f.lumaB) + f.lumaBias) >>
                  6);
  };
  for (size_t x = 0; x < pixels; x += 2, bgra += 8, uyvy += 4) {
    const uint8_t *left = bgra;
    const uint8_t *right = x + 1 < pixels ? bgra + 4 : bgra;
    const int red = (left[2] + right[2]) * 64;
    const int green = (left[1] + right[1]) * 64;
    const int blue = (left[0] + right[0]) * 64;
    const auto chroma = [&](int fromRed, int fromGreen, int fromBlue) {
      return byteOf((mulHigh(red, fromRed) + mulHigh(green, fromGreen) +
                     mulHigh(blue, fromBlue) + 128 * 64 + 32) >>
                    6);
    };
    uyvy[0] = chroma(f.cbR, f.cbG, f.cbB);
    uyvy[1] = luma(left);
    uyvy[2] = chroma(f.crR, f.crG, f.crB);
    uyvy[3] = luma(right);
  }
}

} // namespace
#endif

HWY_BEFORE_NAMESPACE();
namespace PhSimdKernels {
namespace HWY_NAMESPACE {
namespace hn = hwy::HWY_NAMESPACE;

// A pair of pixels per 16-bit lane. A pair's two UYVY words (Cb | Y0 << 8,
// Cr | Y1 << 8) and four BGRA words (B | G << 8, R | A << 8, twice) come
// apart with LoadInterleaved and go back with StoreInterleaved.
void UyvyToBgra(const uint8_t *HWY_RESTRICT uyvy, uint8_t *HWY_RESTRICT bgra,
                size_t pixels, const PhSimdYuvDecode &f) {
  const hn::ScalableTag<uint16_t> du;
  const hn::RebindToSigned<decltype(du)> di;
  using VU = hn::Vec<decltype(du)>;
  using VI = hn::Vec<decltype(di)>;
  const size_t lanes = hn::Lanes(du);
  const VU lowByte = hn::Set(du, 0x00ff);
  const VU opaque = hn::Set(du, 0xff00);
  const VI chromaMiddle = hn::Set(di, 128);
  const VI rounding = hn::Set(di, 16);
  const VI zero = hn::Zero(di);
  const VI byteMax = hn::Set(di, 255);
  const VI lumaOffset = hn::Set(di, f.lumaOffset);
  const VI lumaFactor = hn::Set(di, f.luma);
  const VI redFactor = hn::Set(di, f.red);
  const VI greenCbFactor = hn::Set(di, f.greenCb);
  const VI greenCrFactor = hn::Set(di, f.greenCr);
  const VI blueFactor = hn::Set(di, f.blue);

  const auto bytes = [&](VI value) {
    return hn::BitCast(
        du, hn::Min(hn::Max(hn::ShiftRight<5>(value), zero), byteMax));
  };
  const auto chromaOf = [&](VU word) {
    return hn::ShiftLeft<8>(
        hn::Sub(hn::BitCast(di, hn::And(word, lowByte)), chromaMiddle));
  };
  const auto lumaOf = [&](VU word) {
    return hn::Add(
        hn::MulHigh(hn::ShiftLeft<7>(hn::Sub(
                        hn::BitCast(di, hn::ShiftRight<8>(word)), lumaOffset)),
                    lumaFactor),
        rounding);
  };

  const size_t pairs = pixels / 2;
  size_t pair = 0;
  for (; pair + lanes <= pairs; pair += lanes) {
    VU first, second;
    hn::LoadInterleaved2(
        du, reinterpret_cast<const uint16_t *>(uyvy + pair * 4), first, second);
    const VI cb = chromaOf(first);
    const VI cr = chromaOf(second);
    const VI red = hn::MulHigh(cr, redFactor);
    const VI green =
        hn::Add(hn::MulHigh(cb, greenCbFactor), hn::MulHigh(cr, greenCrFactor));
    const VI blue = hn::MulHigh(cb, blueFactor);
    const auto blueGreen = [&](VI luma) {
      return hn::Or(bytes(hn::Add(luma, blue)),
                    hn::ShiftLeft<8>(bytes(hn::Add(luma, green))));
    };
    const auto redAlpha = [&](VI luma) {
      return hn::Or(bytes(hn::Add(luma, red)), opaque);
    };
    const VI even = lumaOf(first);
    const VI odd = lumaOf(second);
    hn::StoreInterleaved4(blueGreen(even), redAlpha(even), blueGreen(odd),
                          redAlpha(odd), du,
                          reinterpret_cast<uint16_t *>(bgra + pair * 8));
  }
  uyvyToBgraPlain(uyvy + pair * 4, bgra + pair * 8, pixels - pair * 2, f);
}

void BgraToUyvy(const uint8_t *HWY_RESTRICT bgra, uint8_t *HWY_RESTRICT uyvy,
                size_t pixels, const PhSimdYuvEncode &f) {
  const hn::ScalableTag<uint16_t> du;
  const hn::RebindToSigned<decltype(du)> di;
  using VU = hn::Vec<decltype(du)>;
  using VI = hn::Vec<decltype(di)>;
  const size_t lanes = hn::Lanes(du);
  const VU lowByte = hn::Set(du, 0x00ff);
  const VI zero = hn::Zero(di);
  const VI byteMax = hn::Set(di, 255);
  const VI lumaBias = hn::Set(di, f.lumaBias);
  const VI chromaBias = hn::Set(di, 128 * 64 + 32);
  const VI lumaR = hn::Set(di, f.lumaR);
  const VI lumaG = hn::Set(di, f.lumaG);
  const VI lumaB = hn::Set(di, f.lumaB);

  const auto bytes = [&](VI value) {
    return hn::BitCast(
        du, hn::Min(hn::Max(hn::ShiftRight<6>(value), zero), byteMax));
  };
  const auto low = [&](VU word) {
    return hn::BitCast(di, hn::And(word, lowByte));
  };
  const auto high = [&](VU word) {
    return hn::BitCast(di, hn::ShiftRight<8>(word));
  };
  const auto luma = [&](VI r, VI g, VI b) {
    return bytes(
        hn::Add(hn::Add(hn::MulHigh(hn::ShiftLeft<7>(r), lumaR),
                        hn::MulHigh(hn::ShiftLeft<7>(g), lumaG)),
                hn::Add(hn::MulHigh(hn::ShiftLeft<7>(b), lumaB), lumaBias)));
  };

  const size_t pairs = pixels / 2;
  size_t pair = 0;
  for (; pair + lanes <= pairs; pair += lanes) {
    VU evenBlueGreen, evenRedAlpha, oddBlueGreen, oddRedAlpha;
    hn::LoadInterleaved4(
        du, reinterpret_cast<const uint16_t *>(bgra + pair * 8), evenBlueGreen,
        evenRedAlpha, oddBlueGreen, oddRedAlpha);
    const VI r0 = low(evenRedAlpha), g0 = high(evenBlueGreen),
             b0 = low(evenBlueGreen);
    const VI r1 = low(oddRedAlpha), g1 = high(oddBlueGreen),
             b1 = low(oddBlueGreen);
    const VI red = hn::ShiftLeft<6>(hn::Add(r0, r1));
    const VI green = hn::ShiftLeft<6>(hn::Add(g0, g1));
    const VI blue = hn::ShiftLeft<6>(hn::Add(b0, b1));
    const auto chroma = [&](int16_t fromRed, int16_t fromGreen,
                            int16_t fromBlue) {
      return bytes(hn::Add(
          hn::Add(hn::MulHigh(red, hn::Set(di, fromRed)),
                  hn::MulHigh(green, hn::Set(di, fromGreen))),
          hn::Add(hn::MulHigh(blue, hn::Set(di, fromBlue)), chromaBias)));
    };
    const VU first =
        hn::Or(chroma(f.cbR, f.cbG, f.cbB), hn::ShiftLeft<8>(luma(r0, g0, b0)));
    const VU second =
        hn::Or(chroma(f.crR, f.crG, f.crB), hn::ShiftLeft<8>(luma(r1, g1, b1)));
    hn::StoreInterleaved2(first, second, du,
                          reinterpret_cast<uint16_t *>(uyvy + pair * 4));
  }
  bgraToUyvyPlain(bgra + pair * 8, uyvy + pair * 4, pixels - pair * 2, f);
}

} // namespace HWY_NAMESPACE
} // namespace PhSimdKernels
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
namespace PhSimdKernels {
HWY_EXPORT(UyvyToBgra);
HWY_EXPORT(BgraToUyvy);

// Dispatched from inside the namespace, as PhSimdBlend's is: with a single
// target the dispatch is static and needs the unqualified name.
void uyvyToBgra(const uint8_t *uyvy, uint8_t *bgra, size_t pixels,
                const PhSimdYuvDecode &factors) {
  HWY_DYNAMIC_DISPATCH(UyvyToBgra)(uyvy, bgra, pixels, factors);
}
void bgraToUyvy(const uint8_t *bgra, uint8_t *uyvy, size_t pixels,
                const PhSimdYuvEncode &factors) {
  HWY_DYNAMIC_DISPATCH(BgraToUyvy)(bgra, uyvy, pixels, factors);
}
} // namespace PhSimdKernels

void phSimdUyvyToBgra(const uint8_t *uyvy, uint8_t *bgra, size_t pixels,
                      const PhSimdYuvDecode &factors) {
  if (phSimdEnabled())
    PhSimdKernels::uyvyToBgra(uyvy, bgra, pixels, factors);
  else
    uyvyToBgraPlain(uyvy, bgra, pixels, factors);
}

void phSimdBgraToUyvy(const uint8_t *bgra, uint8_t *uyvy, size_t pixels,
                      const PhSimdYuvEncode &factors) {
  if (phSimdEnabled())
    PhSimdKernels::bgraToUyvy(bgra, uyvy, pixels, factors);
  else
    bgraToUyvyPlain(bgra, uyvy, pixels, factors);
}
#endif
