#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhPostEffects.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

class PhGpuCommandBuffer;
class PhGpuTexture;
struct PhViewMotion;

// What surfaces take from what the picture itself shows: the smooth ones mirror
// it, and all are lit by it (PhBouncedLight). What is mirrored is found by
// going along the mirrored rays through its depth. Worked out before the view
// is drawn, for its materials to take in place of the environment
// (lighting.hlsli's phMirroredHere): only they know how much they mirror.
//
// It is the picture before that is mirrored, with what that mirrored itself:
// there is nothing in the first one, nor after a cut.
//
// ⚠️ What is off the edge of the picture, behind something else in it, or seen
// from behind is not known. There the environment is mirrored, as without this.
class PhScreenReflections {
public:
  PhScreenReflections();
  ~PhScreenReflections();

  PhScreenReflections(const PhScreenReflections &) = delete;
  PhScreenReflections &operator=(const PhScreenReflections &) = delete;

  // For the next picture of `view`, which is `width` by `height` and seen from
  // `eye` through `viewProjection`. `drawSeen` draws the opaque things of it
  // into the pass that is open meanwhile, by one sample and lit with
  // PhFrameLighting::drawsSeen. Outside of any pass. `step` is another for each
  // picture that is laid over those before it, or always 0. `occlusion`, of the
  // same picture, or null, is taken in. Null without a picture before it.
  // Without one of the two settings that is left out.
  const PhOcclusionRenderData *
  render(PhGpuCommandBuffer &commands, const std::string &view, double time,
         uint32_t step,
         const std::optional<PhScreenReflectionsSettings> &mirrors,
         const std::optional<PhBouncedLightSettings> &bounces,
         const PhMatrix4f &viewProjection, const PhVector3f &eye, int width,
         int height, const PhViewMotion &motion,
         const PhOcclusionRenderData *occlusion,
         const std::function<void()> &drawSeen);

  // `picture` is what the next one mirrors, at any later `time`; `metres` is
  // its depth (PhSceneDepth). Outside of any pass.
  bool keep(PhGpuCommandBuffer &commands, const std::string &view, double time,
            const PhMatrix4f &viewProjection, PhGpuTexture &picture,
            PhGpuTexture &metres);

private:
  struct Kept;
  struct Impl;
  std::unique_ptr<Impl> _impl;
  std::unordered_map<std::string, Kept> _kept;
};
