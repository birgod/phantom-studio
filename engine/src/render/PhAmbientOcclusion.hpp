#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhPostEffects.hpp"

#include <functional>
#include <memory>
#include <optional>

class PhGpuCommandBuffer;
struct PhOcclusionRenderData;

// How much of the light from all round reaches each point of a view, from the
// depth of what is in it: corners, creases and what stands on a floor get less.
// Worked out before the view is drawn, for its materials to take off that light
// alone (lighting.hlsli): darkening the finished picture would take it off the
// lamps' and off what glows as well.
//
// The same depth says what is close by in the way of a light, which a shadow
// map is too coarse for: the foot of a chair, the pebbles of a path.
//
// ⚠️ Only what the view shows keeps light out. What is off the edge of the
// picture, or behind something else in it, does not.
class PH_API PhAmbientOcclusion {
public:
  PhAmbientOcclusion();
  ~PhAmbientOcclusion();

  PhAmbientOcclusion(const PhAmbientOcclusion &) = delete;
  PhAmbientOcclusion &operator=(const PhAmbientOcclusion &) = delete;

  // Of a light that all comes one way, how far to look towards it.
  struct Contact {
    PhVector3f towards = PhVector3f(0.0f, 1.0f, 0.0f); // normalized
    float metres = 0.0f;
    int light = 0; // PhOcclusionRenderData::contactLight
  };

  // Either or both of the two. For a picture of `width` by `height` seen from
  // `eye` through `viewProjection`. `drawDepth` draws what is in it into the
  // depth map (phDrawMeshDepth) that is open meanwhile. Outside any pass.
  bool render(PhGpuCommandBuffer &commands,
              const std::optional<PhAmbientOcclusionSettings> &settings,
              const std::optional<Contact> &contact,
              const PhMatrix4f &viewProjection, const PhVector3f &eye,
              int width, int height, const std::function<void()> &drawDepth);

  // What the last render() came to, until the next. Null after a failed one.
  const PhOcclusionRenderData *data() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
