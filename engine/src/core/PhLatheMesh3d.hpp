#pragma once

#include "core/PhMesh3d.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PhSplinePath3d;

// What a path leaves when it is turned round the Y axis.
struct PhLatheShape3d {
  int sides = 48;     // round a whole turn
  float step = 0.05f; // along the path, in metres
  // In degrees, from +X over the back (+Z) round to the front.
  float start = 0.0f;
  float turn = 360.0f;
  // The ends of an open path go on straight to the axis: a body, and not a
  // sheet.
  bool solid = true;
};

// How far a point of the path is from the axis counts, and how high it is.
// Whichever way the path was drawn, the surface faces away from the axis, but
// for the inside of a ring or a bowl. Short of a whole turn, a body is shut
// where it was cut, with faces of the material slot `cutSlot`.
//
// The picture on it goes once round a whole turn, from left to right as it is
// seen from outside, and once along the path; on a cut face it lies by the
// metre. `used` is the step it was made with, larger than asked for where that
// would be over two million triangles.
PH_API std::shared_ptr<PhMesh3d> phLatheMesh(const PhSplinePath3d &path,
                                             const PhLatheShape3d &shape,
                                             uint32_t cutSlot = 0,
                                             float *used = nullptr);
