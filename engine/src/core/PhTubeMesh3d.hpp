#pragma once

#include "core/PhMesh3d.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhSplinePath3d;

// A tube round a path.
struct PhTubeShape3d {
  float radius = 0.1f; // times the path's size
  int sides = 16;
  float step = 0.1f; // from ring to ring, in metres
  // The part of the path it goes along, as shares of all of it.
  float from = 0.0f;
  float to = 1.0f;
  bool capped = true;
};

// Cut on the slant where the path has a corner, and joined where it is closed.
// Its UV goes once round it in x, and by the metre along the path in y, from
// the path's beginning: the picture on it stays as the tube grows. Without a
// path, or any part of it, a mesh of nothing. `used` is the step it was made
// with, larger than asked for where that would be over two million triangles.
PH_API std::shared_ptr<PhMesh3d> phTubeMesh(const PhSplinePath3d &path,
                                            const PhTubeShape3d &shape,
                                            float *used = nullptr);
