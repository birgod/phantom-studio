#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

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

// Where in a picture a pixel of another is taken from: x and y of the pixel,
// and 1, by the first three for x and by the others for y, in pixels of both.
using Place = std::array<float, 6>;

// An edge on its way over a picture: what it has passed is there, or is gone.
// Its numbers are the shader's (picture_mix.frag.hlsl).
struct Wipe {
  enum class Kind : uint8_t {
    Straight, // from one side to the other
    Middle,   // two, from the middle to both sides
    Iris,     // a circle around the middle
    Clock,    // a hand that goes round, to the right
  };
  Kind kind = Kind::Straight;
  // From a pixel to how far that is from the middle of what is wiped, in any
  // unit, Y up; and how large that is.
  Place place{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  float width = 1.0f;
  float height = 1.0f;
  // Which way it goes, or where a Clock begins, in degrees counterclockwise
  // from the right.
  float angle = 0.0f;
  float progress = 1.0f; // 0..1
  float softness = 0.0f; // 0..1: all of the way
  int bands = 1;         // as many of them one behind the other
  bool isReversed = false;
  bool isLeaving = false; // what it has passed is gone
};
constexpr size_t kMostWipes = 4;

struct Mix {
  PhGpuTexture *picture = nullptr;
  float opacity = 1.0f;
  Blend blend = Blend::Normal;
  Matte matteMode = Matte::None;
  PhGpuTexture *matte = nullptr; // for any but None
  PhGpuTexture *under = nullptr; // for one that readsUnder()
  std::span<const Wipe> wipes;   // the first kMostWipes of them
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

constexpr size_t kMostMoments = 32;

// Puts `source` over all of `target` as it was at several moments, each as much
// of it: `all` of them, though only `moments` have anything to show. What is
// past an edge of the source is nothing, or as it is there where it goesOn
// (left, top, right, bottom). `area` is where in the target there is any of it
// at all. Outside of any pass.
PH_API bool smear(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                  PhGpuTexture &target, std::span<const Place> moments,
                  size_t all, const std::array<bool, 4> &goesOn,
                  const PhVectorCanvas2d::Box &area);

} // namespace PhPictureMix
