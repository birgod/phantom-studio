#include "PhVectorShape2d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <tesselator.h>

PhVectorShape2d::PhVectorShape2d() {
  _outline.setClosed(true);
  _outline.setInterpolation(PhSplineInterpolation::Linear);
  reset();
}

void PhVectorShape2d::reset() {
  std::vector<PhVector2f> pts = {
      PhVector2f(0.2f, 0.2f),
      PhVector2f(0.8f, 0.2f),
      PhVector2f(0.8f, 0.8f),
      PhVector2f(0.2f, 0.8f),
  };
  setPoints(std::move(pts));
}

std::vector<PhVector2f> PhVectorShape2d::getPoints() const {
  std::vector<PhVector2f> pts;
  pts.reserve(_outline.knotCount());
  for (const auto &k : _outline.knots())
    pts.push_back(k.position);
  return pts;
}

void PhVectorShape2d::setPoints(std::vector<PhVector2f> pts) {
  std::vector<PhSplineKnot2f> knots;
  knots.reserve(pts.size());
  for (const auto &p : pts)
    knots.emplace_back(p);
  _outline.setKnots(std::move(knots));
  _outline.setClosed(true);
}

void PhVectorShape2d::setKnots(std::vector<PhSplineKnot2f> k) {
  _outline.setKnots(std::move(k));
  _outline.setClosed(true);
}

PhVector2f PhVectorShape2d::point(int i) const {
  if (i < 0 || i >= static_cast<int>(_outline.knotCount()))
    return PhVector2f(0.0f, 0.0f);
  return _outline.knots()[i].position;
}

void PhVectorShape2d::setPoint(int i, const PhVector2f &p) {
  if (i < 0 || i >= static_cast<int>(_outline.knotCount()))
    return;
  auto knots = _outline.getKnots();
  knots[i].position = p;
  _outline.setKnots(std::move(knots));
}

void PhVectorShape2d::addPoint(const PhVector2f &p) { _outline.addPoint(p); }

void PhVectorShape2d::insertPoint(int i, const PhVector2f &p) {
  auto knots = _outline.getKnots();
  if (i < 0)
    i = 0;
  if (i > static_cast<int>(knots.size()))
    i = static_cast<int>(knots.size());
  knots.insert(knots.begin() + i, PhSplineKnot2f(p));
  _outline.setKnots(std::move(knots));
}

void PhVectorShape2d::removePoint(int i) {
  auto knots = _outline.getKnots();
  if (i < 0 || i >= static_cast<int>(knots.size()) || knots.size() <= 3)
    return; // keep at least a triangle
  knots.erase(knots.begin() + i);
  _outline.setKnots(std::move(knots));
}

std::vector<PhVector2f> PhVectorShape2d::contour() const {
  if (_outline.knotCount() < 3)
    return {};
  const int sub = _outline.interpolation() == PhSplineInterpolation::Linear
                      ? 1
                      : _tessellation;
  std::vector<PhVector2f> pts = _outline.sample(sub);
  // A closed spline repeats the start as the final sampled endpoint; drop it.
  if (pts.size() > 1) {
    const PhVector2f &a = pts.front();
    const PhVector2f &b = pts.back();
    if (std::abs(a.x() - b.x()) < 1e-6f && std::abs(a.y() - b.y()) < 1e-6f)
      pts.pop_back();
  }
  return pts;
}

namespace {
// Triangulate a closed contour (non-zero winding); all vertices get alpha 1.
void triangulateInterior(const std::vector<PhVector2f> &ring,
                         PhVectorShapeMesh &mesh) {
  TESStesselator *tess = tessNewTess(nullptr);
  if (!tess)
    return;
  std::vector<float> pts;
  pts.reserve(ring.size() * 2);
  for (const PhVector2f &p : ring) {
    pts.push_back(p.x());
    pts.push_back(p.y());
  }
  tessAddContour(tess, 2, pts.data(), sizeof(float) * 2,
                 static_cast<int>(ring.size()));
  if (tessTesselate(tess, TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 2, nullptr)) {
    const TESSreal *verts = tessGetVertices(tess);
    const int vcount = tessGetVertexCount(tess);
    const TESSindex *elems = tessGetElements(tess);
    const int ecount = tessGetElementCount(tess);
    for (int i = 0; i < vcount; ++i) {
      mesh.positions.emplace_back(verts[i * 2], verts[i * 2 + 1]);
      mesh.alphas.push_back(1.0f);
    }
    for (int i = 0; i < ecount; ++i) {
      const TESSindex *poly = &elems[i * 3];
      if (poly[0] == TESS_UNDEF || poly[1] == TESS_UNDEF ||
          poly[2] == TESS_UNDEF)
        continue;
      mesh.indices.push_back(static_cast<uint32_t>(poly[0]));
      mesh.indices.push_back(static_cast<uint32_t>(poly[1]));
      mesh.indices.push_back(static_cast<uint32_t>(poly[2]));
    }
  }
  tessDeleteTess(tess);
}

float signedArea(const std::vector<PhVector2f> &p) {
  float a = 0.0f;
  for (size_t i = 0, n = p.size(); i < n; ++i) {
    const PhVector2f &c = p[i];
    const PhVector2f &d = p[(i + 1) % n];
    a += c.x() * d.y() - d.x() * c.y();
  }
  return 0.5f * a;
}

float cross(const PhVector2f &a, const PhVector2f &b) {
  return a.x() * b.y() - a.y() * b.x();
}

float dot(const PhVector2f &a, const PhVector2f &b) {
  return a.x() * b.x() + a.y() * b.y();
}

float length(const PhVector2f &v) { return std::hypot(v.x(), v.y()); }

PhVector2f normalized(const PhVector2f &v) {
  const float l = length(v);
  return l > 1e-9f ? v * (1.0f / l) : PhVector2f(0.0f, 0.0f);
}

PhVector2f outwardNormal(const PhVector2f &direction, float winding) {
  return PhVector2f(winding * direction.y(), -winding * direction.x());
}

bool lineIntersection(const PhVector2f &a, const PhVector2f &directionA,
                      const PhVector2f &b, const PhVector2f &directionB,
                      PhVector2f &intersection) {
  const float denominator = cross(directionA, directionB);
  if (std::abs(denominator) < 1e-6f)
    return false;
  intersection = a + directionA * (cross(b - a, directionB) / denominator);
  return true;
}

uint32_t appendFeatherVertex(PhVectorShapeMesh &mesh,
                             const PhVector2f &position, float alpha) {
  const uint32_t index = static_cast<uint32_t>(mesh.positions.size());
  mesh.positions.push_back(position);
  mesh.alphas.push_back(alpha);
  return index;
}

struct FeatherJoin {
  PhVector2f incomingOuter;
  PhVector2f outgoingOuter;
  PhVector2f incomingNormal;
  PhVector2f outgoingNormal;
  bool round = false;
};
} // namespace

PhVectorShapeMesh PhVectorShape2d::buildMesh() const {
  PhVectorShapeMesh mesh;
  std::vector<PhVector2f> ring;
  for (const PhVector2f &point : contour()) {
    if (ring.empty() || length(point - ring.back()) > 1e-6f)
      ring.push_back(point);
  }
  if (ring.size() > 1 && length(ring.front() - ring.back()) <= 1e-6f)
    ring.pop_back();
  if (ring.size() < 3)
    return mesh;

  // Solid interior (alpha 1).
  triangulateInterior(ring, mesh);
  if (mesh.empty())
    return mesh;

  if (_fadeWidth <= 0.0f)
    return mesh;

  // Each edge gets its own parallel strip, so the two triangles in that strip
  // interpolate exactly the same alpha plane and cannot expose their diagonal.
  // Convex gaps are filled with round joins; distributing the changing gradient
  // around an arc avoids the single radial crease produced by an averaged
  // vertex normal. Concave offsets meet at their line intersection instead.
  const size_t n = ring.size();
  const float winding = signedArea(ring) >= 0.0f ? 1.0f : -1.0f;
  std::vector<PhVector2f> direction(n);
  std::vector<PhVector2f> normal(n);
  for (size_t i = 0; i < n; ++i) {
    direction[i] = normalized(ring[(i + 1) % n] - ring[i]);
    normal[i] = outwardNormal(direction[i], winding);
  }

  constexpr float miterLimit = 4.0f;
  std::vector<FeatherJoin> joins(n);
  for (size_t i = 0; i < n; ++i) {
    const size_t previous = (i + n - 1) % n;
    FeatherJoin &join = joins[i];
    join.incomingNormal = normal[previous];
    join.outgoingNormal = normal[i];
    join.incomingOuter = ring[i] + join.incomingNormal * _fadeWidth;
    join.outgoingOuter = ring[i] + join.outgoingNormal * _fadeWidth;

    const float turn = cross(direction[previous], direction[i]);
    if (winding * turn > 1e-6f) {
      join.round = true;
      continue;
    }

    if (winding * turn < -1e-6f) {
      PhVector2f intersection;
      if (lineIntersection(join.incomingOuter, direction[previous],
                           join.outgoingOuter, direction[i], intersection) &&
          length(intersection - ring[i]) <= miterLimit * _fadeWidth) {
        join.incomingOuter = intersection;
        join.outgoingOuter = intersection;
        continue;
      }
    }

    const PhVector2f bisector =
        normalized(join.incomingNormal + join.outgoingNormal);
    const PhVector2f fallback =
        ring[i] +
        (length(bisector) > 0.0f ? bisector : join.outgoingNormal) * _fadeWidth;
    join.incomingOuter = fallback;
    join.outgoingOuter = fallback;
  }

  // Parallel strip for every contour edge.
  for (size_t i = 0; i < n; ++i) {
    const size_t next = (i + 1) % n;
    const uint32_t i0 = appendFeatherVertex(mesh, ring[i], 1.0f);
    const uint32_t i1 = appendFeatherVertex(mesh, ring[next], 1.0f);
    const uint32_t o1 =
        appendFeatherVertex(mesh, joins[next].incomingOuter, 0.0f);
    const uint32_t o0 = appendFeatherVertex(mesh, joins[i].outgoingOuter, 0.0f);
    mesh.indices.push_back(i0);
    mesh.indices.push_back(i1);
    mesh.indices.push_back(o1);
    mesh.indices.push_back(i0);
    mesh.indices.push_back(o1);
    mesh.indices.push_back(o0);
  }

  // Rounded convex joins approximate the true radial distance around a key.
  constexpr float maxArcStep = std::numbers::pi_v<float> / 36.0f;
  for (size_t i = 0; i < n; ++i) {
    const FeatherJoin &join = joins[i];
    if (!join.round)
      continue;

    const float sweep =
        std::atan2(cross(join.incomingNormal, join.outgoingNormal),
                   dot(join.incomingNormal, join.outgoingNormal));
    const int segments =
        std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / maxArcStep)));
    const float start =
        std::atan2(join.incomingNormal.y(), join.incomingNormal.x());
    const uint32_t center = appendFeatherVertex(mesh, ring[i], 1.0f);
    uint32_t previous = appendFeatherVertex(mesh, join.incomingOuter, 0.0f);
    for (int segment = 1; segment <= segments; ++segment) {
      const PhVector2f outer =
          segment == segments
              ? join.outgoingOuter
              : ring[i] +
                    PhVector2f(std::cos(start + sweep * segment / segments),
                               std::sin(start + sweep * segment / segments)) *
                        _fadeWidth;
      const uint32_t current = appendFeatherVertex(mesh, outer, 0.0f);
      mesh.indices.push_back(center);
      mesh.indices.push_back(previous);
      mesh.indices.push_back(current);
      previous = current;
    }
  }
  return mesh;
}

PH_REGISTRATION {
  PhType<PhVectorShape2d>("VectorShape2d")
      .module("Scene2d")
      .constructor<>()
      .property(
          "interpolation",
          [](const PhVectorShape2d &m) {
            return static_cast<int>(m.interpolation());
          },
          [](PhVectorShape2d &m, int v) {
            m.setInterpolation(static_cast<PhSplineInterpolation>(v));
          })
      .meta(PhMeta::Enum, "SplineInterpolation")
      .property(
          "fadeWidth", [](const PhVectorShape2d &m) { return m.fadeWidth(); },
          [](PhVectorShape2d &m, float v) { m.setFadeWidth(v); })
      .property(
          "fadeGamma", [](const PhVectorShape2d &m) { return m.fadeGamma(); },
          [](PhVectorShape2d &m, float v) { m.setFadeGamma(v); })
      .property(
          "tessellation",
          [](const PhVectorShape2d &m) { return m.tessellation(); },
          [](PhVectorShape2d &m, int v) { m.setTessellation(v); })
      .property("knots", &PhVectorShape2d::getKnots, &PhVectorShape2d::setKnots)
      .meta(PhMeta::EditorVisible, false);
}
