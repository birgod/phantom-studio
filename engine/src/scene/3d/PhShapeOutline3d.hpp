#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "render/PhPrimitiveBatch.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

// The lines a gizmo shows a shape by, in the space `world` leads from.
struct PhShapeOutline3d {
  PhPrimitiveBatch &batch;
  const PhMatrix4f &world;
  const PhColor &color;
  float widthPx = 2.0f;

  PhVector3f place(const PhVector3f &point) const {
    const auto p = world * PhVector4f(point.x(), point.y(), point.z(), 1.0f);
    return {p(0), p(1), p(2)};
  }
  void line(const PhVector3f &from, const PhVector3f &to) const {
    batch.addLine(place(from), place(to), widthPx, color);
  }
  // Points rather than addCircle's axes: a node may stretch it.
  void ellipse(const PhVector3f &center, const PhVector3f &right,
               const PhVector3f &up) const {
    std::array<PhVector3f, 48> points;
    for (size_t i = 0; i < points.size(); ++i) {
      const float angle =
          2.0f * std::numbers::pi_v<float> * float(i) / float(points.size());
      points[i] =
          place(center + right * std::cos(angle) + up * std::sin(angle));
    }
    batch.addPolyline(points.data(), points.size(), widthPx, color, true);
  }
  void circle(const PhVector3f &center, const PhVector3f &right,
              const PhVector3f &up, float radius) const {
    if (radius > 0.0f)
      ellipse(center, right * radius, up * radius);
  }
  // Round the middle, `size` from side to side.
  void box(const PhVector3f &size) const {
    for (int axis = 0; axis < 3; ++axis)
      for (int side = 0; side < 4; ++side) {
        PhVector3f from = size * 0.5f;
        from[(axis + 1) % 3] *= side & 1 ? 1.0f : -1.0f;
        from[(axis + 2) % 3] *= side & 2 ? 1.0f : -1.0f;
        PhVector3f to = from;
        to[axis] = -from[axis];
        line(from, to);
      }
  }
};
