#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

// Axis-aligned bounding box. Header-only; used for ray picking broad-phase and
// reusable for culling/bounds queries.
struct PhAABB {
  PhVector3f min;
  PhVector3f max;
  bool valid = false;

  bool isValid() const { return valid; }

  void expand(const PhVector3f &p) {
    if (!valid) {
      min = p;
      max = p;
      valid = true;
      return;
    }
    for (int i = 0; i < 3; ++i) {
      min[i] = std::min(min[i], p[i]);
      max[i] = std::max(max[i], p[i]);
    }
  }

  // Round this one placed by `matrix`, by all eight corners: a rotated box's
  // extent is not its transformed min and max.
  PhAABB transformed(const PhMatrix4f &matrix) const {
    if (!valid)
      return {};
    // Along each axis the lowest corner is made of whatever is lower of each
    // side, so that not all eight have to be tried.
    PhVector3f low, high;
    for (int row = 0; row < 3; ++row) {
      float lowest = 0.0f, highest = 0.0f;
      for (int side = 0; side < 3; ++side) {
        const float one = matrix(row, side) * min[side];
        const float other = matrix(row, side) * max[side];
        lowest += std::min(one, other);
        highest += std::max(one, other);
      }
      low[row] = lowest + matrix(row, 3);
      high[row] = highest + matrix(row, 3);
    }
    PhAABB box;
    box.expand(low);
    box.expand(high);
    return box;
  }

  // Slab test. On hit, `tNear` is the entry distance along `dir` (negative when
  // the origin is already inside the box). `dir` need not be normalized — the
  // returned t is in units of `dir`, so it stays comparable across boxes when
  // the same ray is transformed into each box's space.
  bool intersectRay(const PhVector3f &origin, const PhVector3f &dir,
                    float &tNear) const {
    float t0 = -std::numeric_limits<float>::infinity();
    float t1 = std::numeric_limits<float>::infinity();
    for (int i = 0; i < 3; ++i) {
      if (std::abs(dir[i]) < 1e-8f) {
        if (origin[i] < min[i] || origin[i] > max[i])
          return false;
      } else {
        float inv = 1.0f / dir[i];
        float ta = (min[i] - origin[i]) * inv;
        float tb = (max[i] - origin[i]) * inv;
        if (ta > tb)
          std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1)
          return false;
      }
    }
    if (t1 < 0.0f)
      return false; // box entirely behind the ray
    tNear = t0;
    return true;
  }
};
