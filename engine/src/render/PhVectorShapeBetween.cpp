#include "render/PhVectorShape2d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace {

// An outline of Bezier segments by how far along it a place is, 0..1.
class Measured {
public:
  explicit Measured(PhSpline2f outline) : outline(std::move(outline)) {
    const int segments = this->outline.segmentCount();
    _along.reserve(static_cast<size_t>(segments) * kChords + 1);
    _along.push_back(0.0);
    PhVector2f last = this->outline.evaluateSegment(0, 0.0f);
    for (int s = 0; s < segments; ++s)
      for (int i = 1; i <= kChords; ++i) {
        const PhVector2f next =
            this->outline.evaluateSegment(s, static_cast<float>(i) / kChords);
        _along.push_back(_along.back() + (next - last).norm());
        _area += static_cast<double>(last.x()) * next.y() -
                 static_cast<double>(last.y()) * next.x();
        last = next;
      }
    // Of no length, all its points are in one place: one is as far as another.
    const double length = _along.back();
    const bool measures = length > 0.0 && std::isfinite(length);
    for (size_t i = 0; i < _along.size(); ++i)
      _along[i] = measures ? _along[i] / length
                           : static_cast<double>(i) / (_along.size() - 1);
  }

  PhSpline2f outline;

  int segments() const { return outline.segmentCount(); }
  bool goesAroundAs(const Measured &other) const {
    return _area * other._area >= 0.0;
  }
  double ofKnot(int i) const {
    return _along[static_cast<size_t>(i) * kChords];
  }
  // The segment it is in, and how far into that.
  std::pair<int, float> placeAt(double along) const {
    const auto after =
        std::upper_bound(_along.begin() + 1, _along.end() - 1, along);
    const double begin = *(after - 1);
    const double chord = *after - begin;
    const double part = chord > 0.0 ? (along - begin) / chord : 0.0;
    const auto index = static_cast<int>(after - _along.begin()) - 1;
    return {index / kChords,
            static_cast<float>((index % kChords + std::clamp(part, 0.0, 1.0)) /
                               kChords)};
  }
  PhVector2f pointAt(double along) const {
    const auto [segment, t] = placeAt(along);
    return outline.evaluateSegment(segment, t);
  }

  // One more knot at each of these places, which are in order.
  PhSpline2f with(const std::vector<double> &places) const {
    PhSpline2f made = outline;
    int cut = -1;
    float end = 1.0f;
    // From the last on, so that the segments before stay the ones they were.
    for (size_t i = places.size(); i-- > 0;) {
      const auto [segment, t] = placeAt(places[i]);
      if (std::exchange(cut, segment) != segment)
        end = 1.0f;
      made.splitSegment(segment, end > 0.0f ? std::min(t / end, 1.0f) : 0.0f);
      end = t;
    }
    return made;
  }

private:
  static constexpr int kChords = 16;
  std::vector<double> _along; // at the end of each chord
  double _area = 0.0;
};

// The other way along it: around a closed one from where it begins.
PhSpline2f reversed(PhSpline2f outline) {
  std::vector<PhSplineKnot2f> knots = outline.knots();
  std::reverse(knots.begin() + (outline.closed() ? 1 : 0), knots.end());
  for (PhSplineKnot2f &knot : knots)
    std::swap(knot.inTangent, knot.outTangent);
  outline.setKnots(std::move(knots));
  return outline;
}

// A closed outline, begun at that of its knots from which the way around it is
// most like the way around the other; or `anywhere`, where one more knot there
// makes it much more so.
PhSpline2f alignedTo(const Measured &other, const Measured &moved,
                     bool anywhere) {
  constexpr size_t kFew = 32, kMany = 256;
  std::array<PhVector2f, kFew> few;
  std::array<PhVector2f, kMany> many;
  PhVector2f middle(0.0f, 0.0f);
  for (size_t i = 0; i < kFew; ++i) {
    few[i] = other.pointAt(static_cast<double>(i) / kFew);
    middle += few[i] / static_cast<float>(kFew);
  }
  for (size_t i = 0; i < kMany; ++i)
    many[i] = moved.pointAt(static_cast<double>(i) / kMany);

  // Where they are apart by the least, their middles in one place: where the
  // products are the most.
  const auto likeFrom = [&](size_t begin) {
    double like = 0.0;
    for (size_t i = 0; i < kFew; ++i)
      like += (few[i] - middle).dot(many[(begin + i * (kMany / kFew)) % kMany]);
    return like;
  };
  const int count = moved.segments();
  int best = 0;
  double most = 0.0;
  for (int k = 0; k < count; k += 1 + count / 256) {
    const double like =
        likeFrom(static_cast<size_t>(std::lround(moved.ofKnot(k) * kMany)));
    if (k == 0 || like > most + 1e-9) {
      most = like;
      best = k;
    }
  }
  PhSpline2f made = moved.outline;
  if (anywhere) {
    size_t begin = 0;
    double more = most;
    for (size_t i = 0; i < kMany; ++i)
      if (const double like = likeFrom(i); like > more + 1e-9) {
        more = like;
        begin = i;
      }
    // A corner that is about as good stays the beginning.
    if (more > most + 0.02 * std::abs(more)) {
      const auto [segment, t] =
          moved.placeAt(static_cast<double>(begin) / kMany);
      made.splitSegment(segment, t);
      best = segment + 1;
    }
  }
  std::vector<PhSplineKnot2f> knots = made.knots();
  std::rotate(knots.begin(), knots.begin() + best, knots.end());
  made.setKnots(std::move(knots));
  return made;
}

// Points for both where only the other has one. See alignedTo.
void pair(PhSpline2f &a, PhSpline2f &b, bool anywhere) {
  const Measured first(std::move(a));
  Measured second(std::move(b));
  if (first.outline.closed()) {
    if (!first.goesAroundAs(second))
      second = Measured(reversed(second.outline));
    second = Measured(alignedTo(first, second, anywhere));
  }
  const int n = first.segments(), m = second.segments();
  // This near to one another, they are the same place of both.
  const double same = 0.25 / std::max(n, m);
  std::vector<double> forFirst, forSecond;
  double lastOfFirst = 0.0, lastOfSecond = 0.0;
  for (int i = 1, j = 1; i < n || j < m;) {
    const double x = first.ofKnot(i), y = second.ofKnot(j);
    if (i < n && j < m && std::abs(x - y) < same) {
      lastOfFirst = x;
      lastOfSecond = y;
      ++i;
      ++j;
    } else if (j >= m || (i < n && x < y)) {
      lastOfFirst = x;
      lastOfSecond = std::max(lastOfSecond, x);
      forSecond.push_back(lastOfSecond);
      ++i;
    } else {
      lastOfSecond = y;
      lastOfFirst = std::max(lastOfFirst, y);
      forFirst.push_back(lastOfFirst);
      ++j;
    }
  }
  a = first.with(forFirst);
  b = second.with(forSecond);
}

} // namespace

PhVectorShape2d PhVectorShape2d::between(const PhVectorShape2d &from,
                                         const PhVectorShape2d &to,
                                         float progress) {
  if (progress == 0.0f)
    return from;
  if (progress == 1.0f)
    return to;
  PhVectorShape2d made = from;
  made.setFadeWidth(std::lerp(from.fadeWidth(), to.fadeWidth(), progress));
  made.setFadeGamma(std::lerp(from.fadeGamma(), to.fadeGamma(), progress));

  PhSpline2f a = from.outline(), b = to.outline();
  if (a.knotCount() < 2 || b.knotCount() < 2)
    return made;
  if (a.closed() != b.closed() || a.interpolation() != b.interpolation() ||
      a.knotCount() != b.knotCount()) {
    a.toBezier();
    b.toBezier();
    // The closing segment of the other is one of its own to an open one.
    if (b.closed() && !a.closed())
      b.addKnot(b.knots().front());
    b.setClosed(a.closed());
    if (a.knotCount() != b.knotCount())
      pair(a, b, false);
  }
  std::vector<PhSplineKnot2f> knots = a.knots();
  const auto bring = [progress](PhVector2f &at, const PhVector2f &there) {
    at += (there - at) * progress;
  };
  for (size_t i = 0; i < std::min(knots.size(), b.knotCount()); ++i) {
    bring(knots[i].position, b.knots()[i].position);
    bring(knots[i].inTangent, b.knots()[i].inTangent);
    bring(knots[i].outTangent, b.knots()[i].outTangent);
  }
  a.setKnots(std::move(knots));
  made.setOutline(std::move(a));
  return made;
}

std::pair<PhVectorShape2d, PhVectorShape2d>
PhVectorShape2d::matched(const PhVectorShape2d &from,
                         const PhVectorShape2d &to) {
  PhSpline2f a = from.outline(), b = to.outline();
  if (a.closed() != b.closed() || a.knotCount() < 2 || b.knotCount() < 2)
    return {from, to};
  a.toBezier();
  b.toBezier();
  if (!a.closed()) {
    const PhVector2f first =
        a.knots().back().position - a.knots().front().position;
    const PhVector2f second =
        b.knots().back().position - b.knots().front().position;
    if (first.dot(second) < 0.0f)
      b = reversed(std::move(b));
  }
  pair(a, b, true);
  std::pair<PhVectorShape2d, PhVectorShape2d> made{from, to};
  made.first.setOutline(std::move(a));
  made.second.setOutline(std::move(b));
  return made;
}
