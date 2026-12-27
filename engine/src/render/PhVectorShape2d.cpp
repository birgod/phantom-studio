#include "render/PhVectorShape2d.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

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

std::vector<PhVector2f> PhVectorShape2d::points() const {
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
}

void PhVectorShape2d::setKnots(std::vector<PhSplineKnot2f> k) {
  _outline.setKnots(std::move(k));
}

PhVector2f PhVectorShape2d::point(int i) const {
  if (i < 0 || i >= static_cast<int>(_outline.knotCount()))
    return PhVector2f(0.0f, 0.0f);
  return _outline.knots()[i].position;
}

void PhVectorShape2d::setPoint(int i, const PhVector2f &p) {
  if (i < 0 || i >= static_cast<int>(_outline.knotCount()))
    return;
  auto knots = _outline.knots();
  knots[i].position = p;
  _outline.setKnots(std::move(knots));
}

void PhVectorShape2d::addPoint(const PhVector2f &p) { _outline.addPoint(p); }

void PhVectorShape2d::insertPoint(int i, const PhVector2f &p) {
  auto knots = _outline.knots();
  if (i < 0)
    i = 0;
  if (i > static_cast<int>(knots.size()))
    i = static_cast<int>(knots.size());
  knots.insert(knots.begin() + i, PhSplineKnot2f(p));
  _outline.setKnots(std::move(knots));
}

void PhVectorShape2d::removePoint(int i) {
  auto knots = _outline.knots();
  if (i < 0 || i >= static_cast<int>(knots.size()) ||
      knots.size() <= (closed() ? 3u : 2u))
    return;
  knots.erase(knots.begin() + i);
  _outline.setKnots(std::move(knots));
}

std::vector<PhVector2f> PhVectorShape2d::contour() const {
  if (_outline.knotCount() < (closed() ? 3u : 2u))
    return {};
  const int sub = _outline.interpolation() == PhSplineInterpolation::Linear
                      ? 1
                      : _tessellation;
  std::vector<PhVector2f> pts = _outline.sample(sub);
  // A closed spline repeats the start as the final sampled endpoint; drop it.
  if (closed() && pts.size() > 1) {
    const PhVector2f &a = pts.front();
    const PhVector2f &b = pts.back();
    if (std::abs(a.x() - b.x()) < 1e-6f && std::abs(a.y() - b.y()) < 1e-6f)
      pts.pop_back();
  }
  return pts;
}

PhVectorPath PhVectorShape2d::path() const {
  PhVectorPath path;
  if (_outline.knotCount() < (closed() ? 3u : 2u))
    return path;
  const auto &knots = _outline.knots();
  path.moveTo(knots.front().position);
  for (int i = 0; i < _outline.segmentCount(); ++i) {
    const PhVector2f &from = knots[static_cast<size_t>(i)].position;
    const PhVector2f &to =
        knots[(static_cast<size_t>(i) + 1) % knots.size()].position;
    if (_outline.interpolation() == PhSplineInterpolation::Linear)
      path.lineTo(to);
    else // each kind of curve is a cubic between two knots
      path.cubicTo(from + _outline.tangentSegment(i, 0.0f) / 3.0f,
                   to - _outline.tangentSegment(i, 1.0f) / 3.0f, to);
  }
  if (closed())
    path.close();
  return path;
}

std::vector<PhVectorShape2d> PhVectorShape2d::ofPath(const PhVectorPath &path) {
  using Step = PhVectorPath::Step;
  std::vector<PhVectorShape2d> made;
  std::vector<PhSplineKnot2f> knots;
  bool isCurved = false;
  const auto finish = [&](bool closed) {
    if (closed && knots.size() > 1 &&
        (knots.front().position - knots.back().position).norm() < 1e-5f) {
      knots.front().inTangent = knots.back().inTangent;
      knots.pop_back();
    }
    if (knots.size() > 1) {
      PhVectorShape2d &shape = made.emplace_back();
      shape.setClosed(closed);
      shape.setInterpolation(isCurved ? PhSplineInterpolation::Bezier
                                      : PhSplineInterpolation::Linear);
      shape.setKnots(std::move(knots));
    }
    knots.clear();
    isCurved = false;
  };
  size_t next = 0;
  for (const Step step : path.steps) {
    switch (step) {
    case Step::Move:
      finish(false);
      knots.emplace_back(path.points[next++]);
      break;
    case Step::Line:
      knots.emplace_back(path.points[next++]);
      break;
    case Step::Cubic:
      if (!knots.empty())
        knots.back().outTangent = path.points[next] - knots.back().position;
      knots.emplace_back(path.points[next + 2]);
      knots.back().inTangent = path.points[next + 1] - path.points[next + 2];
      isCurved = true;
      next += 3;
      break;
    case Step::Close:
      finish(true);
      break;
    }
  }
  finish(false);
  return made;
}

PhVectorShape2d PhVectorShape2d::moved(const PhVectorTransform &by) const {
  const auto along = [&](const PhVector2f &way) {
    return PhVector2f(by[0] * way.x() + by[2] * way.y(),
                      by[1] * way.x() + by[3] * way.y());
  };
  PhVectorShape2d made = *this;
  std::vector<PhSplineKnot2f> knots = _outline.knots();
  for (PhSplineKnot2f &knot : knots) {
    knot.position = PhVectorTransforms::moved(by, knot.position);
    knot.inTangent = along(knot.inTangent);
    knot.outTangent = along(knot.outTangent);
  }
  made.setKnots(std::move(knots));
  return made;
}

namespace {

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

} // namespace

PhVectorShapeDistanceField
PhVectorShape2d::buildDistanceField(int maxResolution) const {
  if (!closed())
    return {};
  const PhOutlines::Outline ring = contour();
  return PhVectorShapeDistanceField::of({&ring, 1}, _fadeWidth, maxResolution);
}

PhVectorShapeDistanceField
PhVectorShapeDistanceField::of(std::span<const PhOutlines::Outline> outlines,
                               float fadeWidth, int maxResolution) {
  PhVectorShapeDistanceField field;
  struct Side {
    PhVector2f from, to;
  };
  std::vector<Side> sides;
  for (const PhOutlines::Outline &ring : outlines)
    for (size_t i = 0; ring.size() >= 3 && i < ring.size(); ++i)
      sides.push_back({ring[i], ring[(i + 1) % ring.size()]});
  if (sides.empty() || !(fadeWidth > 0.0f))
    return field;

  field.minimum = sides.front().from;
  field.maximum = sides.front().from;
  for (const Side &side : sides) {
    const PhVector2f &point = side.from;
    field.minimum.x() = std::min(field.minimum.x(), point.x());
    field.minimum.y() = std::min(field.minimum.y(), point.y());
    field.maximum.x() = std::max(field.maximum.x(), point.x());
    field.maximum.y() = std::max(field.maximum.y(), point.y());
  }
  field.minimum -= PhVector2f(fadeWidth, fadeWidth);
  field.maximum += PhVector2f(fadeWidth, fadeWidth);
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
  for (const auto &[a, b] : sides) {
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
  for (int y = 0; y < field.height; ++y) {
    const float localY =
        field.minimum.y() + (static_cast<float>(y) + 0.5f) * pixelHeight;
    intersections.clear();
    for (const auto &[a, b] : sides) {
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
              : std::clamp(1.0f - std::sqrt(transformed[y]) / fadeWidth, 0.0f,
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
      .property("interpolation", &PhVectorShape2d::interpolation,
                &PhVectorShape2d::setInterpolation)
      .property("closed", &PhVectorShape2d::closed, &PhVectorShape2d::setClosed)
      .property("fadeWidth", &PhVectorShape2d::fadeWidth,
                &PhVectorShape2d::setFadeWidth)
      .property("fadeGamma", &PhVectorShape2d::fadeGamma,
                &PhVectorShape2d::setFadeGamma)
      .property("tessellation", &PhVectorShape2d::tessellation,
                &PhVectorShape2d::setTessellation)
      .property("knots", &PhVectorShape2d::knots, &PhVectorShape2d::setKnots)
      .meta(PhMeta::EditorVisible, false);
}
