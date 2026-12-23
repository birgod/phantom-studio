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
    PhAABB box;
    for (int corner = 0; valid && corner < 8; ++corner) {
      const auto at =
          matrix * PhVector4f((corner & 1) ? max.x() : min.x(),
                              (corner & 2) ? max.y() : min.y(),
                              (corner & 4) ? max.z() : min.z(), 1.0f);
      box.expand(PhVector3f(at(0), at(1), at(2)));
    }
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
