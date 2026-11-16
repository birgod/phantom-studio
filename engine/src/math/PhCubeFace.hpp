#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>

// The six directions that see everything from a point, and the frame each one
// looks through.
//
// Anything that has to cover every direction from somewhere ends up here: a
// point light working out what it reaches, a camera photographing the whole
// surroundings. Both render the six views and then index them by direction, and
// they must agree about which face a direction falls on and where within it --
// so the frames are defined once, as vectors rather than as a lookAt, and the
// shader side reads the same six (shader/cubeface.hlsli).
namespace PhCubeFace {

// +X, -X, +Y, -Y, +Z, -Z, in that order.
constexpr uint32_t Count = 6;

// The frame of face `face`. The view looks along -normal, which is what the
// engine's perspective matrix expects, so a point's depth in the frame is its
// distance along the normal.
PH_API void basis(uint32_t face, PhVector3f &tangent, PhVector3f &bitangent,
                  PhVector3f &normal);

// World -> clip for face `face` seen from `position`. A 90-degree square
// frustum, which is what makes the six of them meet without gaps or overlap.
PH_API PhMatrix4f viewProjection(uint32_t face, const PhVector3f &position,
                                 float nearPlane, float farPlane);

} // namespace PhCubeFace
