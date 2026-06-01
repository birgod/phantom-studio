#pragma once

#include "PhVector.hpp"
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

// Header-only geometry helpers for debug/gizmo/overlay rendering.
// Appends triangle-list geometry into caller-owned vertex/index vectors.
// GPU-independent — callers upload the results however they like.
// 2D callers: pass PhVector3f with z = 0.
namespace PhDebugDraw {

struct Vertex {
  float x, y, z;
};
static_assert(sizeof(Vertex) == 12);

namespace detail {
inline void perpBasis(const PhVector3f &d, PhVector3f &u, PhVector3f &v) {
  PhVector3f ref(0.0f, 1.0f, 0.0f);
  if (std::abs(d.dot(ref)) > 0.9f)
    ref = PhVector3f(1.0f, 0.0f, 0.0f);
  u = d.cross(ref).normalized();
  v = d.cross(u).normalized();
}
} // namespace detail

// Cylindrical tube segment between p0 and p1.
inline void appendTube(std::vector<Vertex> &verts,
                       std::vector<uint16_t> &indices, const PhVector3f &p0,
                       const PhVector3f &p1, float radius, int segs = 4) {
  PhVector3f d = p1 - p0;
  if (d.norm() < 1e-6f)
    return;
  d.normalize();
  PhVector3f u, v;
  detail::perpBasis(d, u, v);

  const auto base = static_cast<uint16_t>(verts.size());
  for (int i = 0; i < segs; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / segs;
    PhVector3f off = u * (std::cos(a) * radius) + v * (std::sin(a) * radius);
    PhVector3f q0 = p0 + off, q1 = p1 + off;
    verts.push_back({q0.x(), q0.y(), q0.z()});
    verts.push_back({q1.x(), q1.y(), q1.z()});
  }
  for (int i = 0; i < segs; i++) {
    int next = (i + 1) % segs;
    uint16_t a0 = base + static_cast<uint16_t>(i * 2);
    uint16_t a1 = base + static_cast<uint16_t>(i * 2 + 1);
    uint16_t b0 = base + static_cast<uint16_t>(next * 2);
    uint16_t b1 = base + static_cast<uint16_t>(next * 2 + 1);
    indices.insert(indices.end(), {a0, a1, b0, a1, b1, b0});
  }
}

// Circle ring (tube-based) in the plane spanned by ax0 and ax1.
inline void appendCircle(std::vector<Vertex> &verts,
                         std::vector<uint16_t> &indices,
                         const PhVector3f &center, const PhVector3f &ax0,
                         const PhVector3f &ax1, float radius, float tubeRadius,
                         int segs = 16) {
  PhVector3f prev;
  for (int i = 0; i <= segs; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / segs;
    PhVector3f pt =
        center + ax0 * (std::cos(a) * radius) + ax1 * (std::sin(a) * radius);
    if (i > 0)
      appendTube(verts, indices, prev, pt, tubeRadius);
    prev = pt;
  }
}

// Sphere approximated as three orthogonal great circles.
inline void appendSphere(std::vector<Vertex> &verts,
                         std::vector<uint16_t> &indices,
                         const PhVector3f &center, float radius,
                         float tubeRadius, int segs = 16) {
  appendCircle(verts, indices, center, {1, 0, 0}, {0, 1, 0}, radius,
               tubeRadius, segs);
  appendCircle(verts, indices, center, {1, 0, 0}, {0, 0, 1}, radius,
               tubeRadius, segs);
  appendCircle(verts, indices, center, {0, 1, 0}, {0, 0, 1}, radius,
               tubeRadius, segs);
}

// Box as 12 tube edges. halfExtents is relative to center.
inline void appendBox(std::vector<Vertex> &verts,
                      std::vector<uint16_t> &indices,
                      const PhVector3f &center,
                      const PhVector3f &halfExtents, float tubeRadius) {
  const float x = halfExtents.x(), y = halfExtents.y(), z = halfExtents.z();
  PhVector3f c[8] = {
      center + PhVector3f(-x, -y, -z), center + PhVector3f(x, -y, -z),
      center + PhVector3f(x, y, -z),   center + PhVector3f(-x, y, -z),
      center + PhVector3f(-x, -y, z),  center + PhVector3f(x, -y, z),
      center + PhVector3f(x, y, z),    center + PhVector3f(-x, y, z),
  };
  const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                             {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
  for (auto &e : edges)
    appendTube(verts, indices, c[e[0]], c[e[1]], tubeRadius);
}

// Arrow: shaft tube from origin along dir, plus a cone tip.
inline void appendArrow(std::vector<Vertex> &verts,
                        std::vector<uint16_t> &indices,
                        const PhVector3f &origin, const PhVector3f &dir,
                        float length, float shaftRadius, int segs = 8) {
  const float headLen = length * 0.25f;
  const float headRadius = shaftRadius * 3.0f;
  PhVector3f shaftEnd = origin + dir * (length - headLen);
  PhVector3f tip = origin + dir * length;

  appendTube(verts, indices, origin, shaftEnd, shaftRadius, segs);

  PhVector3f u, v;
  detail::perpBasis(dir, u, v);
  const auto base = static_cast<uint16_t>(verts.size());
  for (int i = 0; i < segs; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / segs;
    PhVector3f rim = shaftEnd + u * (std::cos(a) * headRadius) +
                     v * (std::sin(a) * headRadius);
    verts.push_back({rim.x(), rim.y(), rim.z()});
  }
  const uint16_t tipIdx = static_cast<uint16_t>(verts.size());
  verts.push_back({tip.x(), tip.y(), tip.z()});
  for (int i = 0; i < segs; i++) {
    uint16_t i0 = base + static_cast<uint16_t>(i);
    uint16_t i1 = base + static_cast<uint16_t>((i + 1) % segs);
    indices.insert(indices.end(), {i0, tipIdx, i1});
  }
}

// Cone from base center toward dir.
inline void appendCone(std::vector<Vertex> &verts,
                       std::vector<uint16_t> &indices,
                       const PhVector3f &base, const PhVector3f &dir,
                       float length, float radius, int segs = 8) {
  PhVector3f tip = base + dir * length;
  PhVector3f u, v;
  detail::perpBasis(dir, u, v);

  const auto b = static_cast<uint16_t>(verts.size());
  for (int i = 0; i < segs; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / segs;
    PhVector3f rim =
        base + u * (std::cos(a) * radius) + v * (std::sin(a) * radius);
    verts.push_back({rim.x(), rim.y(), rim.z()});
  }
  const uint16_t tipIdx = static_cast<uint16_t>(verts.size());
  verts.push_back({tip.x(), tip.y(), tip.z()});
  const uint16_t centerIdx = static_cast<uint16_t>(verts.size());
  verts.push_back({base.x(), base.y(), base.z()});
  for (int i = 0; i < segs; i++) {
    uint16_t i0 = b + static_cast<uint16_t>(i);
    uint16_t i1 = b + static_cast<uint16_t>((i + 1) % segs);
    indices.insert(indices.end(), {i0, tipIdx, i1});
    indices.insert(indices.end(), {i1, centerIdx, i0});
  }
}

// Camera frustum lines from origin to four far corners and the far rect.
inline void appendFrustum(std::vector<Vertex> &verts,
                          std::vector<uint16_t> &indices,
                          const PhVector3f &origin, const PhVector3f corners[4],
                          float tubeRadius) {
  for (int i = 0; i < 4; i++)
    appendTube(verts, indices, origin, corners[i], tubeRadius);
  for (int i = 0; i < 4; i++)
    appendTube(verts, indices, corners[i], corners[(i + 1) % 4], tubeRadius);
}

// 2D rectangle as 4 tube edges (z = 0).
inline void appendRect2d(std::vector<Vertex> &verts,
                         std::vector<uint16_t> &indices, float x, float y,
                         float w, float h, float tubeRadius) {
  PhVector3f tl(x, y, 0), tr(x + w, y, 0), br(x + w, y + h, 0),
      bl(x, y + h, 0);
  appendTube(verts, indices, tl, tr, tubeRadius);
  appendTube(verts, indices, tr, br, tubeRadius);
  appendTube(verts, indices, br, bl, tubeRadius);
  appendTube(verts, indices, bl, tl, tubeRadius);
}

// 2D circle ring (z = 0).
inline void appendCircle2d(std::vector<Vertex> &verts,
                           std::vector<uint16_t> &indices, float cx, float cy,
                           float radius, float tubeRadius, int segs = 16) {
  appendCircle(verts, indices, {cx, cy, 0.0f}, {1, 0, 0}, {0, 1, 0}, radius,
               tubeRadius, segs);
}

} // namespace PhDebugDraw
