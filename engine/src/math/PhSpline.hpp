#pragma once

#include "math/PhVector.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

// Shared spline used across 2D image warping, the curve editor and 3D paths.
// The evaluation method is selected per-spline by an enum so the same control
// data can be reinterpreted without changing its storage; switching method
// recomputes Bezier handles to preserve the visible shape.
// Monotone is Fritsch-Carlson monotone cubic interpolation: a Hermite spline
// whose per-component knot tangents are limited so the curve never overshoots
// between knots (no wiggle on monotone data).
enum class PhSplineInterpolation { Linear, Bezier, CatmullRom, Monotone };

// One control point. inTangent / outTangent are offsets relative to position
// and are only consulted by Bezier; Linear ignores them and CatmullRom derives
// its tangents from the neighbouring knots.
template <typename V> struct PhSplineKnot {
  V position{};
  V inTangent{};
  V outTangent{};

  PhSplineKnot() = default;
  explicit PhSplineKnot(const V &p) : position(p) {}
};

template <typename V> class PhSpline {
public:
  using Knot = PhSplineKnot<V>;

  PhSpline() = default;

  const std::vector<Knot> &knots() const { return _knots; }
  void setKnots(std::vector<Knot> knots) { _knots = std::move(knots); }
  void addKnot(const Knot &k) { _knots.push_back(k); }
  void addPoint(const V &p) { _knots.emplace_back(p); }
  void clear() { _knots.clear(); }
  size_t knotCount() const { return _knots.size(); }

  PhSplineInterpolation interpolation() const { return _interp; }
  // Switching method keeps the control points and, when moving to Bezier,
  // bakes the tangents the curve had into the handles so it is unchanged; a
  // Linear one takes the Catmull-Rom ones and bends.
  void setInterpolation(PhSplineInterpolation interp);
  // To Bezier with the curve unchanged whatever it was: straight segments get
  // no handles.
  void toBezier();

  // One more knot at localT of a segment. A Linear or Bezier curve keeps its
  // shape; the others go through the place, bent by the new knot.
  void splitSegment(int seg, float localT);

  // Whether the curve goes through a knot without a corner: a Bezier knot with
  // two handles opposite one another.
  bool isSmooth(int i) const;
  // Gives a knot the handles Catmull-Rom would, or takes both away. Makes the
  // spline a Bezier one.
  void setSmooth(int i, bool smooth);

  bool closed() const { return _closed; }
  void setClosed(bool closed) { _closed = closed; }

  // A spline of n knots has n-1 segments when open, n when closed.
  int segmentCount() const;

  // localT in [0,1] across one segment.
  V evaluateSegment(int seg, float localT) const;
  V tangentSegment(int seg, float localT) const;

  // Global t in [0,1] across the whole spline.
  V evaluate(float t) const;

  // Polyline approximation: subdivPerSegment points per segment plus the final
  // endpoint. Empty when there are fewer than two knots.
  std::vector<V> sample(int subdivPerSegment) const;

private:
  // Tangent used by Catmull-Rom (and to seed Bezier handles): the centred
  // difference of the neighbouring knots, with reflected phantom endpoints.
  V catmullTangent(int i) const;
  // Per-knot Fritsch-Carlson monotone tangents (one V per knot), computed
  // independently per component over unit parameter spacing. Closed splines
  // include the last-to-first segment and use periodic knot tangents.
  std::vector<V> monotoneTangents() const;
  const Knot &knotAt(int i) const;

  std::vector<Knot> _knots;
  PhSplineInterpolation _interp = PhSplineInterpolation::CatmullRom;
  bool _closed = false;
};

using PhSpline2f = PhSpline<PhVector2f>;
using PhSpline3f = PhSpline<PhVector3f>;
using PhSplineKnot2f = PhSplineKnot<PhVector2f>;
using PhSplineKnot3f = PhSplineKnot<PhVector3f>;

// ---- inline template implementation ----

template <typename V>
const typename PhSpline<V>::Knot &PhSpline<V>::knotAt(int i) const {
  const int n = static_cast<int>(_knots.size());
  if (_closed)
    return _knots[((i % n) + n) % n];
  if (i < 0)
    i = 0;
  else if (i >= n)
    i = n - 1;
  return _knots[i];
}

template <typename V> V PhSpline<V>::catmullTangent(int i) const {
  const int n = static_cast<int>(_knots.size());
  if (n < 2)
    return V{};
  if (_closed)
    return (knotAt(i + 1).position - knotAt(i - 1).position) * 0.5f;
  // Reflect at open endpoints so the end tangents stay well defined.
  const V prev = (i <= 0) ? (_knots[0].position * 2.0f - _knots[1].position)
                          : _knots[i - 1].position;
  const V next = (i >= n - 1)
                     ? (_knots[n - 1].position * 2.0f - _knots[n - 2].position)
                     : _knots[i + 1].position;
  return (next - prev) * 0.5f;
}

template <typename V> std::vector<V> PhSpline<V>::monotoneTangents() const {
  const int n = static_cast<int>(_knots.size());
  std::vector<V> m(static_cast<size_t>(std::max(n, 0)), V{});
  if (n < 2)
    return m;
  constexpr int D = V::SizeAtCompileTime;
  const int segments = _closed ? n : n - 1;

  // Each component is treated as a 1D function over unit-spaced parameters and
  // limited independently (Fritsch-Carlson), so no axis can overshoot.
  for (int d = 0; d < D; ++d) {
    std::vector<float> delta(segments);
    for (int i = 0; i < segments; ++i)
      delta[i] = _knots[(i + 1) % n].position[d] - _knots[i].position[d];

    std::vector<float> t(n);
    if (_closed) {
      for (int i = 0; i < n; ++i) {
        const float previous = delta[(i + n - 1) % n];
        t[i] =
            previous * delta[i] <= 0.0f ? 0.0f : (previous + delta[i]) * 0.5f;
      }
    } else {
      t[0] = delta[0];
      t[n - 1] = delta[n - 2];
      for (int i = 1; i < n - 1; ++i) {
        t[i] = delta[i - 1] * delta[i] <= 0.0f
                   ? 0.0f
                   : (delta[i - 1] + delta[i]) * 0.5f;
      }
    }

    for (int i = 0; i < segments; ++i) {
      const int next = (i + 1) % n;
      if (delta[i] == 0.0f) {
        t[i] = 0.0f;
        t[next] = 0.0f;
        continue;
      }
      const float a = t[i] / delta[i];
      const float b = t[next] / delta[i];
      const float s = a * a + b * b;
      if (s > 9.0f) {
        const float tau = 3.0f / std::sqrt(s);
        t[i] = tau * a * delta[i];
        t[next] = tau * b * delta[i];
      }
    }
    for (int i = 0; i < n; ++i)
      m[i][d] = t[i];
  }
  return m;
}

template <typename V> int PhSpline<V>::segmentCount() const {
  const int n = static_cast<int>(_knots.size());
  if (n < 2)
    return 0;
  return _closed ? n : n - 1;
}

template <typename V> V PhSpline<V>::evaluateSegment(int seg, float t) const {
  const int n = static_cast<int>(_knots.size());
  if (n == 0)
    return V{};
  if (n == 1)
    return _knots[0].position;

  const V p0 = knotAt(seg).position;
  const V p1 = knotAt(seg + 1).position;

  switch (_interp) {
  case PhSplineInterpolation::Linear:
    return p0 * (1.0f - t) + p1 * t;

  case PhSplineInterpolation::Bezier: {
    const V c0 = p0 + knotAt(seg).outTangent;
    const V c1 = p1 + knotAt(seg + 1).inTangent;
    const float u = 1.0f - t;
    return p0 * (u * u * u) + c0 * (3.0f * u * u * t) +
           c1 * (3.0f * u * t * t) + p1 * (t * t * t);
  }

  case PhSplineInterpolation::CatmullRom:
  case PhSplineInterpolation::Monotone: {
    V m0, m1;
    if (_interp == PhSplineInterpolation::Monotone) {
      const std::vector<V> m = monotoneTangents();
      m0 = m[seg % n];
      m1 = m[(seg + 1) % n];
    } else {
      m0 = catmullTangent(seg);
      m1 = catmullTangent(seg + 1);
    }
    const float t2 = t * t;
    const float t3 = t2 * t;
    // Hermite basis.
    return p0 * (2.0f * t3 - 3.0f * t2 + 1.0f) + m0 * (t3 - 2.0f * t2 + t) +
           p1 * (-2.0f * t3 + 3.0f * t2) + m1 * (t3 - t2);
  }
  }
  return p0;
}

template <typename V> V PhSpline<V>::tangentSegment(int seg, float t) const {
  const int n = static_cast<int>(_knots.size());
  if (n < 2)
    return V{};

  const V p0 = knotAt(seg).position;
  const V p1 = knotAt(seg + 1).position;

  switch (_interp) {
  case PhSplineInterpolation::Linear:
    return p1 - p0;

  case PhSplineInterpolation::Bezier: {
    const V c0 = p0 + knotAt(seg).outTangent;
    const V c1 = p1 + knotAt(seg + 1).inTangent;
    const float u = 1.0f - t;
    return (c0 - p0) * (3.0f * u * u) + (c1 - c0) * (6.0f * u * t) +
           (p1 - c1) * (3.0f * t * t);
  }

  case PhSplineInterpolation::CatmullRom:
  case PhSplineInterpolation::Monotone: {
    V m0, m1;
    if (_interp == PhSplineInterpolation::Monotone) {
      const std::vector<V> m = monotoneTangents();
      m0 = m[seg % n];
      m1 = m[(seg + 1) % n];
    } else {
      m0 = catmullTangent(seg);
      m1 = catmullTangent(seg + 1);
    }
    const float t2 = t * t;
    return p0 * (6.0f * t2 - 6.0f * t) + m0 * (3.0f * t2 - 4.0f * t + 1.0f) +
           p1 * (-6.0f * t2 + 6.0f * t) + m1 * (3.0f * t2 - 2.0f * t);
  }
  }
  return p1 - p0;
}

template <typename V> V PhSpline<V>::evaluate(float t) const {
  const int segs = segmentCount();
  if (segs <= 0)
    return _knots.empty() ? V{} : _knots[0].position;
  t = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(segs);
  int seg = static_cast<int>(t);
  if (seg >= segs)
    seg = segs - 1;
  return evaluateSegment(seg, t - static_cast<float>(seg));
}

template <typename V>
std::vector<V> PhSpline<V>::sample(int subdivPerSegment) const {
  std::vector<V> out;
  const int segs = segmentCount();
  if (segs <= 0)
    return out;
  if (subdivPerSegment < 1)
    subdivPerSegment = 1;
  out.reserve(static_cast<size_t>(segs) * subdivPerSegment + 1);
  for (int s = 0; s < segs; ++s)
    for (int i = 0; i < subdivPerSegment; ++i)
      out.push_back(evaluateSegment(
          s, static_cast<float>(i) / static_cast<float>(subdivPerSegment)));
  if (_closed)
    out.push_back(out.front());
  else
    out.push_back(_knots.back().position);
  return out;
}

template <typename V>
void PhSpline<V>::setInterpolation(PhSplineInterpolation interp) {
  if (_interp == interp)
    return;
  // Seed Bezier handles from the current tangents so the curve keeps its
  // shape; other methods derive everything from the positions.
  if (interp == PhSplineInterpolation::Bezier) {
    const int n = static_cast<int>(_knots.size());
    const std::vector<V> monotone = _interp == PhSplineInterpolation::Monotone
                                        ? monotoneTangents()
                                        : std::vector<V>{};
    for (int i = 0; i < n; ++i) {
      const V m = monotone.empty() ? catmullTangent(i) : monotone[i];
      _knots[i].outTangent = m * (1.0f / 3.0f);
      _knots[i].inTangent = m * (-1.0f / 3.0f);
    }
  }
  _interp = interp;
}

template <typename V> void PhSpline<V>::toBezier() {
  if (_interp == PhSplineInterpolation::Linear) {
    for (Knot &knot : _knots)
      knot = Knot(knot.position);
    _interp = PhSplineInterpolation::Bezier;
  } else {
    setInterpolation(PhSplineInterpolation::Bezier);
  }
}

template <typename V> void PhSpline<V>::splitSegment(int seg, float t) {
  if (seg < 0 || seg >= segmentCount())
    return;
  t = std::clamp(t, 0.0f, 1.0f);
  Knot made(evaluateSegment(seg, t));
  if (_interp == PhSplineInterpolation::Bezier) {
    Knot &from = _knots[seg];
    Knot &to = _knots[(static_cast<size_t>(seg) + 1) % _knots.size()];
    // A straight segment stays two without handles.
    if (from.outTangent.squaredNorm() > 0.0f ||
        to.inTangent.squaredNorm() > 0.0f) {
      // De Casteljau: the handles of both halves.
      const auto between = [t](const V &a, const V &b) {
        return V(a * (1.0f - t) + b * t);
      };
      const V c0(from.position + from.outTangent);
      const V c1(to.position + to.inTangent);
      const V middle = between(c0, c1);
      const V a = between(from.position, c0);
      const V b = between(c1, to.position);
      from.outTangent = a - from.position;
      made.inTangent = between(a, middle) - made.position;
      made.outTangent = between(middle, b) - made.position;
      to.inTangent = b - to.position;
    }
  }
  _knots.insert(_knots.begin() + seg + 1, made);
}

template <typename V> bool PhSpline<V>::isSmooth(int i) const {
  if (_interp != PhSplineInterpolation::Bezier || i < 0 ||
      i >= static_cast<int>(_knots.size()))
    return false;
  const V &in = _knots[i].inTangent;
  const V &out = _knots[i].outTangent;
  const float lengths = in.norm() * out.norm();
  // Within a twentieth of a degree or so.
  return lengths > 0.0f && in.dot(out) < -0.999999f * lengths;
}

template <typename V> void PhSpline<V>::setSmooth(int i, bool smooth) {
  if (i < 0 || i >= static_cast<int>(_knots.size()))
    return;
  toBezier();
  const V m = smooth ? catmullTangent(i) : V{};
  _knots[i].outTangent = m * (1.0f / 3.0f);
  _knots[i].inTangent = m * (-1.0f / 3.0f);
}
