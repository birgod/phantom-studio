#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhPictureMix.hpp"
#include "render/PhPostEffects.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// The light spilling out of the bright parts of a picture: what is above the
// threshold, shrunk by halves until it is a few pixels and widened back up
// through the same sizes, each mixed with the one below. That is a blur as wide
// as the picture for a third more pixels than its first, half-sized step.
//
// Holds the textures render() draws on, of one picture's size, from one call to
// the next; apply() only while it works. The pipelines are shared.
class PH_API PhBloom {
public:
  struct Source {
    PhGpuTexture *texture = nullptr;
    // Multiplies the picture where the threshold is compared, so that it means
    // what is seen. The light comes out unexposed, as the picture is.
    float exposure = 1.0f;
    // The left edge goes on from the right one (a full panorama).
    bool wraps = false;
    // Where there is anything in it; null for all of it. Only what that spreads
    // to is worked out, and it is where the light is afterwards. Not with one
    // that wraps.
    PhPictureMix::Box *area = nullptr;
    // Where the texture holds only a part of the picture: how large all of that
    // is, and where in it the first texel is. There is nothing outside of it,
    // nor at its edges but where they are the picture's.
    PhPictureMix::Size all;
    PhPictureMix::Corner at;
  };

  PhBloom();
  ~PhBloom();

  PhBloom(const PhBloom &) = delete;
  PhBloom &operator=(const PhBloom &) = delete;

  // Work out the light of `source` -- premultiplied, linear in a float texture
  // and a signal in any other. Opens render passes, so call it outside one.
  // Linear light in half the picture's size, to be multiplied with strength();
  // valid until the next call. Null when it cannot be made.
  PhGpuTexture *render(PhGpuCommandBuffer &cb, const Source &source,
                       const PhBloomSettings &settings);
  // The tint and the intensity, which with a lens's light are in it already.
  static PhColor strength(const PhBloomSettings &settings);
  // Whether there is anything to add.
  static bool isSeen(const PhBloomSettings &settings);
  // What render()'s texture is read with.
  PhGpuSampler *sampler() const;

  // `picture` with its light over it, into `target`, both premultiplied and of
  // one format. Light over nothing covers it by as much as it shows. With
  // `area`, outside of which there is nothing in the picture, it is where there
  // is something in the target afterwards, which is one cleared to nothing.
  // `picture` may be a part of what the target is of, as in Source, from `at`.
  bool apply(PhGpuCommandBuffer &cb, PhGpuTexture &picture,
             PhGpuTexture &target, const PhBloomSettings &settings,
             PhPictureMix::Box *area = nullptr, PhPictureMix::Corner at = {});

  // A part of a picture, from `at` in all of it.
  struct Part {
    PhGpuTexture *texture = nullptr;
    PhPictureMix::Corner at;
  };
  // A picture with its light. That goes on over nearly all of it, but away from
  // where it comes from it is as smooth as a picture an eighth of the size
  // shows it, and to draw on every pixel for that takes most of the time.
  struct Glow {
    PhPictureMix::Box area; // where there is anything; before: in the picture
    PhPictureMix::Box fine; // where there is more to see than smooth light
    // The light around that, premultiplied, for all there is to draw
    // (PhPictureMix::Mix::lit).
    std::shared_ptr<PhGpuTexture> wide;
    bool isSignal = true; // what that holds, as the target does
  };
  // What of a picture as large as `all`, with nothing outside of `area`, its
  // light has to be worked out for in full. Empty where a picture is too small
  // to be told apart like that.
  static PhPictureMix::Box nearOf(const PhPictureMix::Box &area,
                                  PhPictureMix::Size all);
  // As apply(), but with what is near alone in `target`, which has room for
  // that. `glow` comes with its first two boxes.
  bool applyNear(PhGpuCommandBuffer &cb, const Part &picture,
                 const Part &target, PhPictureMix::Size all,
                 const PhBloomSettings &settings, Glow &glow);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
