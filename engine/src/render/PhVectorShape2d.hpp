#pragma once

#include "core/PhOutlines.hpp"
#include "core/PhVectorPath.hpp"
#include "math/PhSpline.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

// What closed outlines enclose, and a soft edge outside of it, as a raster:
// offset geometry can overlap at concave corners, self-intersections, or tight
// curvature.
struct PH_API PhVectorShapeDistanceField {
  PhVector2f minimum{};
  PhVector2f maximum{};
  int width = 0;
  int height = 0;
  std::vector<uint8_t> alphas;

  bool empty() const { return width <= 0 || height <= 0 || alphas.empty(); }

  static PhVectorShapeDistanceField
  of(std::span<const PhOutlines::Outline> outlines, float fadeWidth,
     int maxResolution);
};

// Reusable polygon shape: a closed outline (straight polygon or curved via the
// shared spline) with a soft edge fade. Drawn as a filled surface (MadMapper-
// style) — the fill colour lives on the component. An open one is a line with
// no inside: nothing of it is filled. Headless and reflection-
// serialisable; the renderer consumes either its path or curved-fade field.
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

  // The curve itself: where along it a place is, and its handles.
  const PhSpline2f &outline() const { return _outline; }
  void setOutline(PhSpline2f outline) { _outline = std::move(outline); }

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

  // The outline as it is, its curves not cut into pieces. Empty without the
  // points for one.
  PhVectorPath path() const;

  // The outlines of a path, each as one of these.
  static std::vector<PhVectorShape2d> ofPath(const PhVectorPath &path);
  // Itself with all its points moved so. Its fade is as wide as before.
  PhVectorShape2d moved(const PhVectorTransform &by) const;

  // Of its fade: empty without one, and for an open outline.
  PhVectorShapeDistanceField buildDistanceField(int maxResolution = 512) const;

  // Reset to a default centred quad inset within the unit square.
  void reset();

  // What one is on the way to another: the first at 0, the other at 1, and
  // beyond them past either. With as many points in both, each goes to the one
  // of its place in the order. With more in one, the other gets points where
  // those are along it, which leave its shape as it was, and a closed one is
  // gone around from where the two are most alike. It is closed or not as the
  // first is, until it is the other.
  static PhVectorShape2d between(const PhVectorShape2d &from,
                                 const PhVectorShape2d &to, float progress);
  // The two of them as they are, with as many points in both: each lies where
  // the one of its place in the order is most like it, so that between() goes
  // the shortest way, also from a square to a circle, that have as many as they
  // are. The second may begin elsewhere and go the other way around. Where only
  // one is closed, or has no outline, they are given back untouched.
  static std::pair<PhVectorShape2d, PhVectorShape2d>
  matched(const PhVectorShape2d &from, const PhVectorShape2d &to);

private:
  PhSpline2f _outline;
  float _fadeWidth = 0.0f;
  float _fadeGamma = 1.0f;
  int _tessellation = 16;
};
