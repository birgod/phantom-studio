// Compiled once for each instruction set (Highway's foreach_target includes
// this file again for each); what is outside HWY_NAMESPACE is compiled once.
#include "simd/PhSimdYuv.hpp"

#include "simd/PhSimd.hpp"
#include "simd/PhSimdTargets.hpp"

#include <algorithm>
#include <cstring>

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

// Cb Y0 Cr Y1 of each pair, in 8-bit units with 6 fractional bits, rounding
// bias included: what both depths take their samples from.
template <int kShift, class Emit>
void encodePairsPlain(const uint8_t *bgra, size_t pixels,
                      const PhSimdYuvEncode &f, Emit &&emit) {
  constexpr int kRounding = 1 << (kShift - 1);
  // A channel << 7, and a pair's sum << 6, land with 6 fractional bits.
  const auto luma = [&f](const uint8_t *pixel) {
    return mulHigh(pixel[2] * 128, f.lumaR) + mulHigh(pixel[1] * 128, f.lumaG) +
           mulHigh(pixel[0] * 128, f.lumaB) + f.lumaBias + kRounding;
  };
  for (size_t x = 0; x < pixels; x += 2, bgra += 8) {
    const uint8_t *left = bgra;
    const uint8_t *right = x + 1 < pixels ? bgra + 4 : bgra;
    const int red = (left[2] + right[2]) * 64;
    const int green = (left[1] + right[1]) * 64;
    const int blue = (left[0] + right[0]) * 64;
    const auto chroma = [&](int fromRed, int fromGreen, int fromBlue) {
      return mulHigh(red, fromRed) + mulHigh(green, fromGreen) +
             mulHigh(blue, fromBlue) + 128 * 64 + kRounding;
    };
    emit(chroma(f.cbR, f.cbG, f.cbB), luma(left), chroma(f.crR, f.crG, f.crB),
         luma(right));
  }
}

void bgraToUyvyPlain(const uint8_t *bgra, uint8_t *uyvy, size_t pixels,
                     const PhSimdYuvEncode &f) {
  encodePairsPlain<6>(bgra, pixels, f, [&](int cb, int y0, int cr, int y1) {
    uyvy[0] = byteOf(cb >> 6);
    uyvy[1] = byteOf(y0 >> 6);
    uyvy[2] = byteOf(cr >> 6);
    uyvy[3] = byteOf(y1 >> 6);
    uyvy += 4;
  });
}

inline uint16_t tenBitsOf(int value) {
  return static_cast<uint16_t>(std::clamp(value >> 4, 0, 1023));
}

void bgraToUyvy10Plain(const uint8_t *bgra, uint16_t *samples, size_t pixels,
                       const PhSimdYuvEncode &f) {
  encodePairsPlain<4>(bgra, pixels, f, [&](int cb, int y0, int cr, int y1) {
    samples[0] = tenBitsOf(cb);
    samples[1] = tenBitsOf(y0);
    samples[2] = tenBitsOf(cr);
    samples[3] = tenBitsOf(y1);
    samples += 4;
  });
}

void packV210Plain(const uint16_t *samples, uint8_t *v210, size_t words) {
  for (size_t word = 0; word < words; ++word, samples += 3, v210 += 4) {
    const uint32_t packed = samples[0] |
                            static_cast<uint32_t>(samples[1]) << 10 |
                            static_cast<uint32_t>(samples[2]) << 20;
    // v210 is little-endian, as is every host the engine runs on.
    std::memcpy(v210, &packed, sizeof(packed));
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

// The pairs a vector at a time, as the plain loop's: Cb, Y0, Cr and Y1 of
// each pair shifted down by kShift and clamped to kMax, for `emit` to store.
// Returns the pairs done; the ragged end is left to the plain loop.
template <int kShift, int kMax, class Emit>
size_t EncodePairs(const uint8_t *HWY_RESTRICT bgra, size_t pixels,
                   const PhSimdYuvEncode &f, Emit &&emit) {
  const hn::ScalableTag<uint16_t> du;
  const hn::RebindToSigned<decltype(du)> di;
  using VU = hn::Vec<decltype(du)>;
  using VI = hn::Vec<decltype(di)>;
  const size_t lanes = hn::Lanes(du);
  const VU lowByte = hn::Set(du, 0x00ff);
  const VI zero = hn::Zero(di);
  const VI sampleMax = hn::Set(di, kMax);
  constexpr int kRounding = 1 << (kShift - 1);
  const VI lumaBias = hn::Set(di, static_cast<int16_t>(f.lumaBias + kRounding));
  const VI chromaBias = hn::Set(di, 128 * 64 + kRounding);
  const VI lumaR = hn::Set(di, f.lumaR);
  const VI lumaG = hn::Set(di, f.lumaG);
  const VI lumaB = hn::Set(di, f.lumaB);

  const auto sample = [&](VI value) {
    return hn::Min(hn::Max(hn::ShiftRight<kShift>(value), zero), sampleMax);
  };
  const auto low = [&](VU word) {
    return hn::BitCast(di, hn::And(word, lowByte));
  };
  const auto high = [&](VU word) {
    return hn::BitCast(di, hn::ShiftRight<8>(word));
  };
  const auto luma = [&](VI r, VI g, VI b) {
    return sample(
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
      return sample(hn::Add(
          hn::Add(hn::MulHigh(red, hn::Set(di, fromRed)),
                  hn::MulHigh(green, hn::Set(di, fromGreen))),
          hn::Add(hn::MulHigh(blue, hn::Set(di, fromBlue)), chromaBias)));
    };
    emit(pair, hn::BitCast(du, chroma(f.cbR, f.cbG, f.cbB)),
         hn::BitCast(du, luma(r0, g0, b0)),
         hn::BitCast(du, chroma(f.crR, f.crG, f.crB)),
         hn::BitCast(du, luma(r1, g1, b1)));
  }
  return pair;
}

void BgraToUyvy(const uint8_t *HWY_RESTRICT bgra, uint8_t *HWY_RESTRICT uyvy,
                size_t pixels, const PhSimdYuvEncode &f) {
  const hn::ScalableTag<uint16_t> du;
  using VU = hn::Vec<decltype(du)>;
  const size_t pair = EncodePairs<6, 255>(
      bgra, pixels, f, [&](size_t at, VU cb, VU y0, VU cr, VU y1) {
        hn::StoreInterleaved2(hn::Or(cb, hn::ShiftLeft<8>(y0)),
                              hn::Or(cr, hn::ShiftLeft<8>(y1)), du,
                              reinterpret_cast<uint16_t *>(uyvy + at * 4));
      });
  bgraToUyvyPlain(bgra + pair * 8, uyvy + pair * 4, pixels - pair * 2, f);
}

void BgraToUyvy10(const uint8_t *HWY_RESTRICT bgra,
                  uint16_t *HWY_RESTRICT samples, size_t pixels,
                  const PhSimdYuvEncode &f) {
  const hn::ScalableTag<uint16_t> du;
  using VU = hn::Vec<decltype(du)>;
  const size_t pair = EncodePairs<4, 1023>(
      bgra, pixels, f, [&](size_t at, VU cb, VU y0, VU cr, VU y1) {
        hn::StoreInterleaved4(cb, y0, cr, y1, du, samples + at * 4);
      });
  bgraToUyvy10Plain(bgra + pair * 8, samples + pair * 4, pixels - pair * 2, f);
}

// Three samples to a word: LoadInterleaved3 parts a vector's worth of words
// into their first, second and third samples, which widen and shift into
// place.
void PackV210(const uint16_t *HWY_RESTRICT samples, uint8_t *HWY_RESTRICT v210,
              size_t groups) {
#if HWY_TARGET == HWY_SSE2
  // SSE2 has no byte shuffle, and Highway's LoadInterleaved3 without one is
  // far slower than the plain loop: a UHD frame took 33 ms rather than 6.
  packV210Plain(samples, v210, groups * 4);
#else
  const hn::ScalableTag<uint16_t> d16;
  const hn::RepartitionToWide<decltype(d16)> d32;
  const size_t lanes = hn::Lanes(d16);
  const size_t words = groups * 4;
  const auto pack = [](auto first, auto second, auto third) {
    return hn::Or(hn::Or(first, hn::ShiftLeft<10>(second)),
                  hn::ShiftLeft<20>(third));
  };
  size_t word = 0;
  for (; word + lanes <= words; word += lanes) {
    hn::Vec<decltype(d16)> first, second, third;
    hn::LoadInterleaved3(d16, samples + word * 3, first, second, third);
    auto *out = reinterpret_cast<uint32_t *>(v210 + word * 4);
    hn::StoreU(pack(hn::PromoteLowerTo(d32, first),
                    hn::PromoteLowerTo(d32, second),
                    hn::PromoteLowerTo(d32, third)),
               d32, out);
    hn::StoreU(pack(hn::PromoteUpperTo(d32, first),
                    hn::PromoteUpperTo(d32, second),
                    hn::PromoteUpperTo(d32, third)),
               d32, out + lanes / 2);
  }
  packV210Plain(samples + word * 3, v210 + word * 4, words - word);
#endif
}

} // namespace HWY_NAMESPACE
} // namespace PhSimdKernels
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
namespace PhSimdKernels {
HWY_EXPORT(UyvyToBgra);
HWY_EXPORT(BgraToUyvy);
HWY_EXPORT(BgraToUyvy10);
HWY_EXPORT(PackV210);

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
void bgraToUyvy10(const uint8_t *bgra, uint16_t *samples, size_t pixels,
                  const PhSimdYuvEncode &factors) {
  HWY_DYNAMIC_DISPATCH(BgraToUyvy10)(bgra, samples, pixels, factors);
}
void packV210(const uint16_t *samples, uint8_t *v210, size_t groups) {
  HWY_DYNAMIC_DISPATCH(PackV210)(samples, v210, groups);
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

void phSimdBgraToUyvy10(const uint8_t *bgra, uint16_t *samples, size_t pixels,
                        const PhSimdYuvEncode &factors) {
  if (phSimdEnabled())
    PhSimdKernels::bgraToUyvy10(bgra, samples, pixels, factors);
  else
    bgraToUyvy10Plain(bgra, samples, pixels, factors);
}

void phSimdPackV210(const uint16_t *samples, uint8_t *v210, size_t groups) {
  if (phSimdEnabled())
    PhSimdKernels::packV210(samples, v210, groups);
  else
    packV210Plain(samples, v210, groups * 4);
}
#endif
