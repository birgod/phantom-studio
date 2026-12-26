#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>

// Where something works that has an area of its own.
enum class PhFalloffArea {
  Everywhere,
  Sphere,
  Box,
  Linear, // more and more along an axis, and all of it from there on
};
enum class PhFalloffAxis { X, Y, Z };

// Where a force on particles (PhParticleForce) or an effector of copies
// (PhCopyEffector) works, and how much of it gets where:
// shader/area_share.hlsli works it out.
struct PH_API PhFalloff {
  PhFalloffArea area = PhFalloffArea::Sphere;
  // How much of the way from the edge to the middle it takes to come to its
  // full strength; 0 has all of it right from the edge. Of a Linear one the
  // way is from its beginning to its end.
  float falloff = 0.5f;
  // Works round the area in place of in it.
  bool outside = false;
  PhFalloffAxis direction = PhFalloffAxis::X; // Linear
  // How much there is over that way, 0 its beginning and 1 its end. No keys:
  // it begins softly and comes to all of it softly.
  PhAnimationChannel falloffCurve;

  // As the shaders read them: the curve's values from its beginning to its end,
  // and which of the areas it is, the Linear ones an axis each.
  static constexpr int Samples = 64;
  using Curve = std::array<float, Samples>;
  Curve curve() const; // zeros without one
  float areaCode() const;
  // 1 where it works outside, and 2 where there is a curve.
  float howCode() const;
  // How much of it there is at `at` in the area's own frame, `half` the way
  // through it, with its curve() at hand: as shader/area_share.hlsli has it.
  float share(const PhVector3f &at, const PhVector3f &half,
              const Curve &curve) const;

  bool hasCurve(const PhAnimationChannel &curve) const;
};
