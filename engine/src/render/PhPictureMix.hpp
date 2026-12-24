#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <cstdint>

class PhGpuCommandBuffer;

// Pictures drawn on their own, put together: what a group of layers is drawn
// with. All premultiplied, of one size and one format, each texel over the one
// at the same place. RGBA16F ones hold linear light, others a signal.
namespace PhPictureMix {

using Blend = PhVectorCanvas2d::Blend;

// What another picture leaves of one: as much as it covers, or as it is light
// where it does. Its numbers are the shader's (picture_mix.frag.hlsl).
enum class Matte : uint8_t { None, Alpha, InvertedAlpha, Luma, InvertedLuma };

// Whether what is under it has to be there as a picture, and not only as what
// the pass draws on.
PH_API bool readsUnder(Blend blend);

struct Mix {
  PhGpuTexture *picture = nullptr;
  float opacity = 1.0f;
  Blend blend = Blend::Normal;
  Matte matteMode = Matte::None;
  PhGpuTexture *matte = nullptr; // for any but None
  PhGpuTexture *under = nullptr; // for one that readsUnder()
};

// Into the open pass, whose viewport is all of its target. False when it was
// not drawn.
PH_API bool draw(PhGpuCommandBuffer &commands, const Mix &mix,
                 PhGpuTextureFormat format, PhGpuSampleCount samples);

// Puts `source`, out of focus by a Gaussian of `sigma` pixels, over all of
// `target`. Beyond its edges the source goes on as it is there: what is outside
// of a picture is not known, and is rarely nothing. Outside of any pass.
PH_API bool blur(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                 PhGpuTexture &target, float sigma);

} // namespace PhPictureMix
