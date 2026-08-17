#include "PhVectorShape2d.hpp"
#include "PhReflection.hpp"
#include <cmath>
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
} // namespace

PhVectorShapeMesh PhVectorShape2d::buildMesh() const {
  PhVectorShapeMesh mesh;
  const std::vector<PhVector2f> ring = contour();
  if (ring.size() < 3)
    return mesh;

  // Solid interior (alpha 1).
  triangulateInterior(ring, mesh);
  if (mesh.empty())
    return mesh;

  if (_fadeWidth <= 0.0f)
    return mesh;

  // Outward feather skirt: offset each outline vertex along its outward normal
  // by fadeWidth and bridge with a quad strip going alpha 1 -> 0. Outward sense
  // follows the polygon winding.
  const size_t n = ring.size();
  const float outward = signedArea(ring) >= 0.0f ? 1.0f : -1.0f;
  std::vector<PhVector2f> normal(n, PhVector2f(0.0f, 0.0f));
  for (size_t i = 0; i < n; ++i) {
    const PhVector2f &a = ring[i];
    const PhVector2f &b = ring[(i + 1) % n];
    PhVector2f e = b - a;
    const float len = std::hypot(e.x(), e.y());
    if (len < 1e-9f)
      continue;
    // Edge outward normal (rotate the edge direction by -90 for CCW winding).
    const PhVector2f en(outward * e.y() / len, -outward * e.x() / len);
    normal[i] = normal[i] + en;
    normal[(i + 1) % n] = normal[(i + 1) % n] + en;
  }

  const uint32_t base = static_cast<uint32_t>(mesh.positions.size());
  for (size_t i = 0; i < n; ++i) {
    PhVector2f nrm = normal[i];
    const float l = std::hypot(nrm.x(), nrm.y());
    if (l > 1e-9f)
      nrm = PhVector2f(nrm.x() / l, nrm.y() / l);
    // inner (on the outline, alpha 1) then outer (offset, alpha 0).
    mesh.positions.push_back(ring[i]);
    mesh.alphas.push_back(1.0f);
    mesh.positions.push_back(ring[i] + nrm * _fadeWidth);
    mesh.alphas.push_back(0.0f);
  }
  for (size_t i = 0; i < n; ++i) {
    const uint32_t i0 = base + static_cast<uint32_t>(i) * 2; // inner i
    const uint32_t o0 = i0 + 1;                              // outer i
    const uint32_t i1 =
        base + static_cast<uint32_t>((i + 1) % n) * 2; // inner i+1
    const uint32_t o1 = i1 + 1;                        // outer i+1
    mesh.indices.push_back(i0);
    mesh.indices.push_back(i1);
    mesh.indices.push_back(o1);
    mesh.indices.push_back(i0);
    mesh.indices.push_back(o1);
    mesh.indices.push_back(o0);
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
