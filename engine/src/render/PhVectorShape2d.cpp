#include "render/PhVectorShape2d.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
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

void distanceTransform1d(const std::vector<float> &source,
                         std::vector<float> &distance, float stepSquared) {
  const int n = static_cast<int>(source.size());
  distance.assign(source.size(), std::numeric_limits<float>::infinity());
  std::vector<int> sites;
  std::vector<float> boundaries;
  sites.reserve(source.size());
  boundaries.reserve(source.size() + 1);

  for (int q = 0; q < n; ++q) {
    if (!std::isfinite(source[q]))
      continue;
    float boundary = -std::numeric_limits<float>::infinity();
    while (!sites.empty()) {
      const int p = sites.back();
      boundary = ((source[q] + stepSquared * q * q) -
                  (source[p] + stepSquared * p * p)) /
                 (2.0f * stepSquared * (q - p));
      if (boundary > boundaries.back())
        break;
      sites.pop_back();
      boundaries.pop_back();
    }
    if (sites.empty())
      boundary = -std::numeric_limits<float>::infinity();
    sites.push_back(q);
    boundaries.push_back(boundary);
  }
  if (sites.empty())
    return;
  boundaries.push_back(std::numeric_limits<float>::infinity());

  size_t site = 0;
  for (int q = 0; q < n; ++q) {
    while (boundaries[site + 1] < q)
      ++site;
    const float delta = static_cast<float>(q - sites[site]);
    distance[q] = source[sites[site]] + stepSquared * delta * delta;
  }
}

uint32_t appendFeatherVertex(PhVectorShapeMesh &mesh,
                             const PhVector2f &position, float alpha) {
  const uint32_t index = static_cast<uint32_t>(mesh.positions.size());
  mesh.positions.push_back(position);
  mesh.alphas.push_back(alpha);
  return index;
}

struct FeatherJoin {
  PhVector2f incomingInner;
  PhVector2f outgoingInner;
  PhVector2f incomingOuter;
  PhVector2f outgoingOuter;
  PhVector2f cornerOuter;
  PhVector2f incomingNormal;
  PhVector2f outgoingNormal;
  bool round = false;
  bool concave = false;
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
  // Convex gaps are filled with round joins. A concave key trims both parallel
  // strips before their miter and fills the ends with one triangle each. This
  // keeps every fade plane continuous without overlapping or fanning triangles.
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
    const size_t next = (i + 1) % n;
    FeatherJoin &join = joins[i];
    join.incomingInner = ring[i];
    join.outgoingInner = ring[i];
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
        const PhVector2f incomingInner =
            intersection - join.incomingNormal * _fadeWidth;
        const PhVector2f outgoingInner =
            intersection - join.outgoingNormal * _fadeWidth;
        const float incomingTrim =
            dot(ring[i] - incomingInner, direction[previous]);
        const float outgoingTrim = dot(outgoingInner - ring[i], direction[i]);
        if (incomingTrim >= 0.0f &&
            incomingTrim <= length(ring[i] - ring[previous]) &&
            outgoingTrim >= 0.0f &&
            outgoingTrim <= length(ring[next] - ring[i])) {
          join.incomingInner = incomingInner;
          join.outgoingInner = outgoingInner;
          join.incomingOuter = intersection;
          join.outgoingOuter = intersection;
          join.cornerOuter = intersection;
          join.concave = true;
        }
      }
      continue;
    }

    const PhVector2f bisector =
        normalized(join.incomingNormal + join.outgoingNormal);
    const PhVector2f fallback =
        ring[i] +
        (length(bisector) > 0.0f ? bisector : join.outgoingNormal) * _fadeWidth;
    join.incomingOuter = fallback;
    join.outgoingOuter = fallback;
  }

  // If two concave trims consume the same short edge, keep that edge parallel
  // and let its endpoint strips overlap instead of folding the geometry.
  for (size_t i = 0; i < n; ++i) {
    const size_t next = (i + 1) % n;
    const float edgeLength = length(ring[next] - ring[i]);
    const float startTrim =
        joins[i].concave ? dot(joins[i].outgoingInner - ring[i], direction[i])
                         : 0.0f;
    const float endTrim =
        joins[next].concave
            ? dot(ring[next] - joins[next].incomingInner, direction[i])
            : 0.0f;
    if (startTrim + endTrim <= edgeLength + 1e-6f)
      continue;

    for (size_t key : {i, next}) {
      FeatherJoin &join = joins[key];
      if (!join.concave)
        continue;
      const size_t previous = (key + n - 1) % n;
      join.incomingInner = ring[key];
      join.outgoingInner = ring[key];
      join.incomingOuter = ring[key] + normal[previous] * _fadeWidth;
      join.outgoingOuter = ring[key] + normal[key] * _fadeWidth;
      join.concave = false;
    }
  }

  // Parallel strip for every contour edge.
  for (size_t i = 0; i < n; ++i) {
    const size_t next = (i + 1) % n;
    const uint32_t i0 = appendFeatherVertex(mesh, joins[i].outgoingInner, 1.0f);
    const uint32_t i1 =
        appendFeatherVertex(mesh, joins[next].incomingInner, 1.0f);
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

  // The two concave end triangles meet only along the true distance-field
  // bisector. Their outer vertex is zero alpha and both inner edges are solid.
  for (size_t i = 0; i < n; ++i) {
    const FeatherJoin &join = joins[i];
    if (!join.concave)
      continue;

    const uint32_t incoming =
        appendFeatherVertex(mesh, join.incomingInner, 1.0f);
    const uint32_t center = appendFeatherVertex(mesh, ring[i], 1.0f);
    const uint32_t outgoing =
        appendFeatherVertex(mesh, join.outgoingInner, 1.0f);
    const uint32_t outer = appendFeatherVertex(mesh, join.cornerOuter, 0.0f);
    mesh.indices.insert(mesh.indices.end(),
                        {incoming, center, outer, center, outgoing, outer});
  }

  // Rounded convex joins approximate radial distance around a key.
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

PhVectorShapeDistanceField
PhVectorShape2d::buildDistanceField(int maxResolution) const {
  PhVectorShapeDistanceField field;
  std::vector<PhVector2f> ring = contour();
  if (ring.size() > 1 && length(ring.front() - ring.back()) <= 1e-6f)
    ring.pop_back();
  if (ring.size() < 3 || _fadeWidth <= 0.0f)
    return field;

  field.minimum = ring.front();
  field.maximum = ring.front();
  for (const PhVector2f &point : ring) {
    field.minimum.x() = std::min(field.minimum.x(), point.x());
    field.minimum.y() = std::min(field.minimum.y(), point.y());
    field.maximum.x() = std::max(field.maximum.x(), point.x());
    field.maximum.y() = std::max(field.maximum.y(), point.y());
  }
  field.minimum -= PhVector2f(_fadeWidth, _fadeWidth);
  field.maximum += PhVector2f(_fadeWidth, _fadeWidth);
  const PhVector2f extent = field.maximum - field.minimum;
  if (extent.x() <= 1e-6f || extent.y() <= 1e-6f)
    return {};

  maxResolution = std::clamp(maxResolution, 32, 2048);
  if (extent.x() >= extent.y()) {
    field.width = maxResolution;
    field.height = std::max(32, static_cast<int>(std::lround(
                                    maxResolution * extent.y() / extent.x())));
  } else {
    field.height = maxResolution;
    field.width = std::max(32, static_cast<int>(std::lround(
                                   maxResolution * extent.x() / extent.y())));
  }

  const size_t pixelCount =
      static_cast<size_t>(field.width) * static_cast<size_t>(field.height);
  const float infinity = std::numeric_limits<float>::infinity();
  std::vector<float> distanceSquared(pixelCount, infinity);
  std::vector<uint8_t> inside(pixelCount, 0);
  const float pixelWidth = extent.x() / field.width;
  const float pixelHeight = extent.y() / field.height;

  auto rasterX = [&](float x) {
    return (x - field.minimum.x()) / pixelWidth - 0.5f;
  };
  auto rasterY = [&](float y) {
    return (y - field.minimum.y()) / pixelHeight - 0.5f;
  };
  for (size_t i = 0; i < ring.size(); ++i) {
    const PhVector2f &a = ring[i];
    const PhVector2f &b = ring[(i + 1) % ring.size()];
    const float ax = rasterX(a.x());
    const float ay = rasterY(a.y());
    const float bx = rasterX(b.x());
    const float by = rasterY(b.y());
    const int steps = std::max(
        1, static_cast<int>(std::ceil(
               std::max(std::abs(bx - ax), std::abs(by - ay)) * 2.0f)));
    for (int step = 0; step <= steps; ++step) {
      const float t = static_cast<float>(step) / steps;
      const int x =
          std::clamp(static_cast<int>(std::lround(ax + (bx - ax) * t)), 0,
                     field.width - 1);
      const int y =
          std::clamp(static_cast<int>(std::lround(ay + (by - ay) * t)), 0,
                     field.height - 1);
      distanceSquared[static_cast<size_t>(y) * field.width + x] = 0.0f;
    }
  }

  std::vector<float> intersections;
  intersections.reserve(ring.size());
  for (int y = 0; y < field.height; ++y) {
    const float localY =
        field.minimum.y() + (static_cast<float>(y) + 0.5f) * pixelHeight;
    intersections.clear();
    for (size_t i = 0; i < ring.size(); ++i) {
      const PhVector2f &a = ring[i];
      const PhVector2f &b = ring[(i + 1) % ring.size()];
      if ((a.y() > localY) == (b.y() > localY))
        continue;
      intersections.push_back(a.x() + (b.x() - a.x()) * (localY - a.y()) /
                                          (b.y() - a.y()));
    }
    std::sort(intersections.begin(), intersections.end());
    for (size_t i = 0; i + 1 < intersections.size(); i += 2) {
      const int first =
          std::max(0, static_cast<int>(std::ceil(rasterX(intersections[i]))));
      const int last =
          std::min(field.width - 1,
                   static_cast<int>(std::floor(rasterX(intersections[i + 1]))));
      for (int x = first; x <= last; ++x)
        inside[static_cast<size_t>(y) * field.width + x] = 1;
    }
  }

  std::vector<float> source(field.width);
  std::vector<float> transformed;
  std::vector<float> horizontal(pixelCount, infinity);
  for (int y = 0; y < field.height; ++y) {
    const size_t row = static_cast<size_t>(y) * field.width;
    std::copy_n(distanceSquared.begin() + row, field.width, source.begin());
    distanceTransform1d(source, transformed, pixelWidth * pixelWidth);
    std::copy(transformed.begin(), transformed.end(), horizontal.begin() + row);
  }

  source.resize(field.height);
  field.alphas.resize(pixelCount);
  for (int x = 0; x < field.width; ++x) {
    for (int y = 0; y < field.height; ++y)
      source[y] = horizontal[static_cast<size_t>(y) * field.width + x];
    distanceTransform1d(source, transformed, pixelHeight * pixelHeight);
    for (int y = 0; y < field.height; ++y) {
      const size_t pixel = static_cast<size_t>(y) * field.width + x;
      const float alpha =
          inside[pixel]
              ? 1.0f
              : std::clamp(1.0f - std::sqrt(transformed[y]) / _fadeWidth, 0.0f,
                           1.0f);
      field.alphas[pixel] = static_cast<uint8_t>(std::lround(alpha * 255.0f));
    }
  }
  for (int x = 0; x < field.width; ++x) {
    field.alphas[x] = 0;
    field.alphas[static_cast<size_t>(field.height - 1) * field.width + x] = 0;
  }
  for (int y = 0; y < field.height; ++y) {
    field.alphas[static_cast<size_t>(y) * field.width] = 0;
    field.alphas[static_cast<size_t>(y) * field.width + field.width - 1] = 0;
  }
  return field;
}

PH_REGISTRATION {
  PhType<PhVectorShape2d>("VectorShape2d")
      .module("Render")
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
