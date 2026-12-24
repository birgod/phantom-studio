#pragma once

#include "math/PhSpline.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <vector>

// CPU triangle mesh of a filled polygon shape. Positions are in node-local
// space; `alphas` is the per-vertex feather weight (1 in the solid interior,
// ramping to 0 across the soft edge skirt). The renderer multiplies the fill
// colour's alpha by it.
struct PhVectorShapeMesh {
  std::vector<PhVector2f> positions;
  std::vector<float> alphas;
  std::vector<uint32_t> indices;

  bool empty() const { return indices.empty(); }
};

struct PhVectorShapeDistanceField {
  PhVector2f minimum{};
  PhVector2f maximum{};
  int width = 0;
  int height = 0;
  std::vector<uint8_t> alphas;

  bool empty() const { return width <= 0 || height <= 0 || alphas.empty(); }
};

// Reusable polygon shape: a closed outline (straight polygon or curved via the
// shared spline) with a soft edge fade. Drawn as a filled surface (MadMapper-
// style) — the fill colour lives on the component. An open one is a line with
// no inside: nothing of it is filled. Headless and reflection-
// serialisable; the renderer consumes either its mesh or curved-fade field.
class PH_API PhVectorShape2d {
public:
  PhVectorShape2d();

  // Soft edge width in local units (0 = hard edge). The feather extends outward
  // from the outline; gamma shapes its opacity curve without changing the
  // geometry, and 1 preserves the default curve.
  float fadeWidth() const { return _fadeWidth; }
  void setFadeWidth(float w) { _fadeWidth = w < 0.0f ? 0.0f : w; }
  float fadeGamma() const { return _fadeGamma; }
  void setFadeGamma(float gamma) { _fadeGamma = gamma < 0.01f ? 0.01f : gamma; }

  PhSplineInterpolation interpolation() const {
    return _outline.interpolation();
  }
  void setInterpolation(PhSplineInterpolation i) {
    _outline.setInterpolation(i);
  }

  bool closed() const { return _outline.closed(); }
  void setClosed(bool closed) { _outline.setClosed(closed); }

  // Polyline subdivisions per spline segment (curved outlines).
  int tessellation() const { return _tessellation; }
  void setTessellation(int t) { _tessellation = t < 1 ? 1 : t; }

  // Outline control points, in local space.
  std::vector<PhVector2f> points() const;
  void setPoints(std::vector<PhVector2f> pts);
  size_t pointCount() const { return _outline.knotCount(); }
  PhVector2f point(int i) const;
  void setPoint(int i, const PhVector2f &p);
  void addPoint(const PhVector2f &p);
  void insertPoint(int i, const PhVector2f &p);
  // Keeps a triangle, or the two ends of an open one.
  void removePoint(int i);

  // Full knot storage (preserves Bezier tangents) for serialization.
  std::vector<PhSplineKnot2f> knots() const { return _outline.knots(); }
  void setKnots(std::vector<PhSplineKnot2f> k);

  // Sampled contour (polyline) for tessellation and overlay drawing. A closed
  // one does not have its first point again at the end.
  std::vector<PhVector2f> contour() const;

  // Triangulated filled interior (libtess2, non-zero winding) plus an outward
  // feather skirt when fadeWidth > 0. Empty for < 3 points and
  // for an open outline.
  PhVectorShapeMesh buildMesh() const;

  // Raster distance field used by fades, whose offset geometry can overlap at
  // concave corners, self-intersections, or tight curvature.
  PhVectorShapeDistanceField buildDistanceField(int maxResolution = 512) const;

  // Reset to a default centred quad inset within the unit square.
  void reset();

private:
  PhSpline2f _outline;
  float _fadeWidth = 0.0f;
  float _fadeGamma = 1.0f;
  int _tessellation = 16;
};
