#pragma once

#include "reflection/PhApi.hpp"

// How the segment starting at a keyframe is interpolated toward the next key.
// The left key of a segment owns its outgoing interpolation.
enum class PhKeyInterp {
  Constant, // hold the left value until the next key
  Linear,   // straight line between the two key values
  Bezier,   // cubic Hermite using the keys' out/in tangents
  Auto, // cubic Hermite with tangents derived from neighbours (no overshoot)
};

// One scalar keyframe. Tangents are slopes in value-per-second and are only
// consulted by Bezier; Auto derives them from the neighbouring keys.
struct PhKeyframe {
  double time = 0.0; // seconds
  double value = 0.0;
  double inTangent = 0.0;  // value/second
  double outTangent = 0.0; // value/second
  PhKeyInterp interp = PhKeyInterp::Auto;

  PhKeyframe() = default;
  PhKeyframe(double t, double v, PhKeyInterp i = PhKeyInterp::Auto)
      : time(t), value(v), interp(i) {}
};
