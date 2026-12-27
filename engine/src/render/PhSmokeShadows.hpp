#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhVolumeDraw.hpp"

#include <cstdint>
#include <optional>

class PhGpuCommandBuffer;
class PhGpuTexture;

// Smoke that is in the way of light. Of `draw`, what says where the box is and
// what the smoke in it looks like.
struct PhSmokeCaster {
  PhVolumeDraw draw;
  PhGpuTexture *smoke = nullptr;
  uint32_t layers = 0xffffffffu; // that it is in
};

// Where a light shines from, and which way if all of it goes one way: metres
// are then of the world along that.
struct PhSmokeLight {
  PhVector3f position = PhVector3f::Zero();
  PhVector3f direction = PhVector3f::Zero(); // normalized
  bool isDirectional = false;
  float range = 0.0f; // of one that is not
};

// Metres along a light from where the smoke begins to where it ends, for what
// is between to be told apart: nothing if none is in its way.
PH_API std::optional<PhVector2f> phSmokeReach(const PhSmokeLight &light,
                                              const PhSmokeCaster &smoke);

// Adds what hides of `smoke` to the pixels of a pass on an RGBA16F whose
// viewport is what `viewProjection`, one of the light's depth views, shows.
// `reach` is that of all the smoke in the light's way. False when there is
// nothing to draw with.
PH_API bool phDrawSmokeShadow(PhGpuCommandBuffer &commands,
                              const PhSmokeCaster &smoke,
                              const PhSmokeLight &light,
                              const PhMatrix4f &viewProjection,
                              const PhVector2f &reach);
