#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

class PhGpuCommandBuffer;

// Pictures drawn on their own, put together: what a group of layers is drawn
// with. All premultiplied and of one format. RGBA16F ones hold linear light,
// others a signal.
namespace PhPictureMix {

using Blend = PhVectorCanvas2d::Blend;

// What another picture leaves of one: as much as it covers, or as it is light
// where it does. Its numbers are the shader's (picture_mix.frag.hlsl).
enum class Matte : uint8_t { None, Alpha, InvertedAlpha, Luma, InvertedLuma };

// What a picture is painted over with, all that is left of it then being how
// much of it there is. Its numbers are the shader's too.
enum class Paint : uint8_t { None, Black, Red, Green, Blue };

// Whether what is under it has to be there as a picture, and not only as what
// the pass draws on: the GPU's own blending cannot do it.
PH_API bool readsUnder(Blend blend, PhGpuTextureFormat format);

// Where in a picture a pixel of another is taken from: x and y of the pixel,
// and 1, by the first three for x and by the others for y, in pixels of both.
using Place = std::array<float, 6>;

using Box = PhVectorCanvas2d::Box;
struct Size {
  uint32_t width = 0, height = 0;
};

// What something goes over on its way.
struct Extent {
  // From a pixel to how far that is from the middle of it, in any unit, Y up;
  // and how large it is.
  Place place{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  float width = 1.0f;
  float height = 1.0f;
};

// An edge on its way over a picture: what it has passed is there, or is gone.
// Its numbers are the shader's (picture_mix.frag.hlsl).
struct Wipe : Extent {
  enum class Kind : uint8_t {
    Straight, // from one side to the other
    Middle,   // two, from the middle to both sides
    Iris,     // a circle around the middle
    Clock,    // a hand that goes round, to the right
  };
  Kind kind = Kind::Straight;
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

// A band of light on its way over a picture, on what there is of it.
struct Shine : Extent {
  // Which way it goes, in degrees counterclockwise from the right.
  float angle = 0.0f;
  // 0..1: from right before the picture to right behind it.
  float progress = 0.0f;
  float band = 0.3f;     // how wide it is, 1 being all of the way
  float softness = 1.0f; // 0..1: all of it
  // Added to the picture, as a signal, and may be past white.
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  float dim = 0.0f; // 0..1: how much darker it is beside it, while it goes
};
constexpr size_t kMostShines = 4;

// Whole pixels from the first one of all there is to draw.
struct Corner {
  int x = 0, y = 0;
};

// Each texel is put over the one at the same place. A texture may hold only a
// part of it all, and then says which: there is nothing outside of one.
struct Mix {
  PhGpuTexture *picture = nullptr;
  float opacity = 1.0f;
  Blend blend = Blend::Normal;
  Matte matteMode = Matte::None;
  PhGpuTexture *matte = nullptr; // for any but None
  PhGpuTexture *under = nullptr; // for one that readsUnder()
  std::span<const Wipe> wipes;   // the first kMostWipes of them
  std::span<const Shine> shines; // the first kMostShines of them
  Paint paint = Paint::None;
  // Where the first texels are: of what is drawn into, and so of `under`, of
  // the picture and of the matte. A Wipe's and a Shine's pixels are of it all.
  Corner at, pictureAt, matteAt;
  // With a size, that of all there is to draw: the picture is the light all
  // over that, only smaller (PhBloom::Glow), and is not seen in `without`.
  Size lit;
  Box without;
};

// Into the open pass, whose viewport goes over all of its target. False when it
// was not drawn.
PH_API bool draw(PhGpuCommandBuffer &commands, const Mix &mix,
                 PhGpuTextureFormat format, PhGpuSampleCount samples);

// Where a picture may have something when each of its pixels is made of what is
// up to `x` and `y` pixels around its place in another, between two of which
// it is taken linearly, and that has nothing outside of `area`.
PH_API Box spread(const Box &area, Size from, Size to, float x, float y);

// Puts `source`, out of focus by a Gaussian of `sigma` pixels, over all of
// `target`. Beyond its edges the source goes on as it is there: what is outside
// of a picture is not known, and is rarely nothing. Outside of any pass.
//
// With `area`, outside of which there is nothing in the source, only what that
// spreads to is worked out, and it is that afterwards. The target is one that
// is cleared to nothing then.
PH_API bool blur(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                 PhGpuTexture &target, float sigma, Box *area = nullptr);

// How far around a thing a blur of `sigma` may show something of it.
PH_API int blurReach(float sigma);

constexpr size_t kMostMoments = 32;

// Puts `source` over all of `target` as it was at several moments, each as much
// of it: `all` of them, though only `moments` have anything to show. What is
// past an edge of the source is nothing, or as it is there where it goesOn
// (left, top, right, bottom). `area` is where in the target there is any of it
// at all. Outside of any pass.
PH_API bool smear(PhGpuCommandBuffer &commands, PhGpuTexture &source,
                  PhGpuTexture &target, std::span<const Place> moments,
                  size_t all, const std::array<bool, 4> &goesOn,
                  const Box &area);

} // namespace PhPictureMix
