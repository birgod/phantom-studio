// Compiled once for each instruction set (Highway's foreach_target includes
// this file again for each); what is outside HWY_NAMESPACE is compiled once.
#include "simd/PhSimdBlend.hpp"

#include "simd/PhSimd.hpp"
#include "simd/PhSimdTargets.hpp"

#include <algorithm>
#include <array>

#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "simd/PhSimdBlend.cpp"
#include <hwy/foreach_target.h> // before highway.h
#include <hwy/highway.h>

#ifndef PH_SIMD_BLEND_PLAIN
#define PH_SIMD_BLEND_PLAIN
namespace {

// The definition: what every instruction set gives, byte for byte.
template <PhSimdBlendMode Mode> float blendChannel(float base, float over) {
  if constexpr (Mode == PhSimdBlendMode::Add)
    return std::min(1.0f, base + over);
  else if constexpr (Mode == PhSimdBlendMode::Multiply)
    return base * over;
  else if constexpr (Mode == PhSimdBlendMode::Screen)
    return 1.0f - (1.0f - base) * (1.0f - over);
  else
    return over;
}

// A byte as 0..1: times the reciprocal, not divided by 255 -- a division is
// slow on every instruction set, and the kernel then ran no faster than the
// plain loop. The two differ in the last bit for 126 of the 256 bytes.
inline float unitOf(uint8_t value) {
  return static_cast<float>(value) * (1.0f / 255.0f);
}
inline uint8_t byteOf(float value) {
  return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

template <PhSimdBlendMode Mode>
void blendPlain(uint8_t *dst, const uint8_t *over, size_t pixels,
                float opacity) {
  for (size_t i = 0; i < pixels; ++i, dst += 4, over += 4) {
    const float a = unitOf(over[3]) * opacity;
    for (int c = 0; c < 3; ++c) {
      const float base = unitOf(dst[c]);
      dst[c] = byteOf(blendChannel<Mode>(base, unitOf(over[c])) * a +
                      base * (1.0f - a));
    }
    dst[3] = byteOf(a + unitOf(dst[3]) * (1.0f - a));
  }
}

} // namespace
#endif

HWY_BEFORE_NAMESPACE();
namespace PhSimdKernels {
namespace HWY_NAMESPACE {
namespace hn = hwy::HWY_NAMESPACE;

template <PhSimdBlendMode Mode, class D, class V>
HWY_INLINE V blendLanes(D d, V base, V over) {
  if constexpr (Mode == PhSimdBlendMode::Add)
    return hn::Min(hn::Set(d, 1.0f), hn::Add(base, over));
  else if constexpr (Mode == PhSimdBlendMode::Multiply)
    return hn::Mul(base, over);
  else if constexpr (Mode == PhSimdBlendMode::Screen) {
    const V one = hn::Set(d, 1.0f);
    return hn::Sub(one, hn::Mul(hn::Sub(one, base), hn::Sub(one, over)));
  } else
    return over;
}

// A vector of bytes, a channel of as many pixels as it holds, is worked on as
// four quarters of floats and put back: reading and writing the pixels a whole
// vector of bytes at a time is what makes it worth it (a quarter's worth at a
// time was no faster than the plain loop).
template <PhSimdBlendMode Mode>
void blendRow(uint8_t *HWY_RESTRICT dst, const uint8_t *HWY_RESTRICT over,
              size_t pixels, float opacity) {
  const hn::ScalableTag<uint8_t> d8;
  const hn::Repartition<int16_t, decltype(d8)> d16;
  const hn::Repartition<int32_t, decltype(d8)> d32;
  const hn::Repartition<float, decltype(d8)> df;
  using V8 = hn::Vec<decltype(d8)>;
  using VF = hn::Vec<decltype(df)>;
  const size_t lanes = hn::Lanes(d8);
  const VF zero = hn::Zero(df);
  const VF one = hn::Set(df, 1.0f);
  const VF full = hn::Set(df, 255.0f);
  const VF half = hn::Set(df, 0.5f);
  const VF inverse = hn::Set(df, 1.0f / 255.0f);
  const VF strength = hn::Set(df, opacity);

  // Quarter Q of a channel, 0..1.
  const auto unit = [&]<int Q>(V8 bytes) {
    const auto words =
        Q < 2 ? hn::PromoteLowerTo(d16, bytes) : hn::PromoteUpperTo(d16, bytes);
    const auto ints = Q % 2 == 0 ? hn::PromoteLowerTo(d32, words)
                                 : hn::PromoteUpperTo(d32, words);
    return hn::Mul(hn::ConvertTo(df, ints), inverse);
  };
  const auto toInts = [&](VF value) {
    value = hn::Min(hn::Max(value, zero), one);
    return hn::ConvertTo(d32, hn::Add(hn::Mul(value, full), half));
  };
  const auto pack = [&](auto q0, auto q1, auto q2, auto q3) {
    return hn::OrderedDemote2To(d8, hn::OrderedDemote2To(d16, q0, q1),
                                hn::OrderedDemote2To(d16, q2, q3));
  };

  size_t i = 0;
  for (; i + lanes <= pixels; i += lanes) {
    V8 br, bg, bb, ba, oR, oG, oB, oA;
    hn::LoadInterleaved4(d8, dst + i * 4, br, bg, bb, ba);
    hn::LoadInterleaved4(d8, over + i * 4, oR, oG, oB, oA);
    // One quarter of every channel.
    const auto quarter = [&]<int Q>() {
      const VF a = hn::Mul(unit.template operator()<Q>(oA), strength);
      const VF rest = hn::Sub(one, a);
      const auto mix = [&](V8 base8, V8 over8) {
        const VF base = unit.template operator()<Q>(base8);
        return toInts(
            hn::Add(hn::Mul(blendLanes<Mode>(
                                df, base, unit.template operator()<Q>(over8)),
                            a),
                    hn::Mul(base, rest)));
      };
      return std::array{
          mix(br, oR), mix(bg, oG), mix(bb, oB),
          toInts(hn::Add(a, hn::Mul(unit.template operator()<Q>(ba), rest)))};
    };
    const auto q0 = quarter.template operator()<0>();
    const auto q1 = quarter.template operator()<1>();
    const auto q2 = quarter.template operator()<2>();
    const auto q3 = quarter.template operator()<3>();
    hn::StoreInterleaved4(pack(q0[0], q1[0], q2[0], q3[0]),
                          pack(q0[1], q1[1], q2[1], q3[1]),
                          pack(q0[2], q1[2], q2[2], q3[2]),
                          pack(q0[3], q1[3], q2[3], q3[3]), d8, dst + i * 4);
  }
  blendPlain<Mode>(dst + i * 4, over + i * 4, pixels - i, opacity);
}

void BlendRgba8(uint8_t *dst, const uint8_t *over, size_t pixels,
                PhSimdBlendMode mode, float opacity) {
  switch (mode) {
  case PhSimdBlendMode::Add:
    return blendRow<PhSimdBlendMode::Add>(dst, over, pixels, opacity);
  case PhSimdBlendMode::Multiply:
    return blendRow<PhSimdBlendMode::Multiply>(dst, over, pixels, opacity);
  case PhSimdBlendMode::Screen:
    return blendRow<PhSimdBlendMode::Screen>(dst, over, pixels, opacity);
  case PhSimdBlendMode::Normal:
  default:
    return blendRow<PhSimdBlendMode::Normal>(dst, over, pixels, opacity);
  }
}

} // namespace HWY_NAMESPACE
} // namespace PhSimdKernels
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
namespace PhSimdKernels {
HWY_EXPORT(BlendRgba8);

// Dispatched from inside the namespace: with a single target (arm64, NEON
// only) HWY_DYNAMIC_DISPATCH is static dispatch, N_NEON::FUNC_NAME, which a
// qualified name outside the namespace does not survive.
void blendRgba8(uint8_t *dst, const uint8_t *over, size_t pixels,
                PhSimdBlendMode mode, float opacity) {
  HWY_DYNAMIC_DISPATCH(BlendRgba8)(dst, over, pixels, mode, opacity);
}
} // namespace PhSimdKernels

void phSimdBlendRgba8(uint8_t *dst, const uint8_t *over, size_t pixels,
                      PhSimdBlendMode mode, float opacity) {
  if (phSimdEnabled()) {
    PhSimdKernels::blendRgba8(dst, over, pixels, mode, opacity);
    return;
  }
  switch (mode) {
  case PhSimdBlendMode::Add:
    return blendPlain<PhSimdBlendMode::Add>(dst, over, pixels, opacity);
  case PhSimdBlendMode::Multiply:
    return blendPlain<PhSimdBlendMode::Multiply>(dst, over, pixels, opacity);
  case PhSimdBlendMode::Screen:
    return blendPlain<PhSimdBlendMode::Screen>(dst, over, pixels, opacity);
  case PhSimdBlendMode::Normal:
  default:
    return blendPlain<PhSimdBlendMode::Normal>(dst, over, pixels, opacity);
  }
}
#endif
