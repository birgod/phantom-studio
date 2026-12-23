#include "math/PhSplinePath3d.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {

using Eigen::Vector3f;
using Eigen::Vector4f;

// Of a segment.
constexpr int kSteps = 32;
// Points nearer than this are one, in metres.
constexpr float kNear = 1e-6f;

Vector3f placeOf(const PhVector4f &knot) {
  return knot.toEigen().head<3>();
}

// The part of `up` square to `front`; nothing where they go the same way.
std::optional<Vector3f> squared(const Vector3f &up, const Vector3f &front) {
  const Vector3f across = up - front * up.dot(front);
  const float length = across.norm();
  if (!(length > 0.045f * up.norm()) || length < 1e-9f)
    return std::nullopt;
  return Vector3f(across / length);
}

// Upright, or as a node that looks straight up or down has it.
Vector3f anyUp(const Vector3f &up, const Vector3f &front) {
  if (const auto kept = squared(up, front))
    return *kept;
  if (const auto kept =
          squared(Vector3f(0.0f, 0.0f, front.y() > 0.0f ? -1.0f : 1.0f), front))
    return *kept;
  return *squared(Vector3f::UnitY(), front);
}

// `up` turned as little as takes the one way to the other.
Vector3f carried(const Vector3f &up, const Vector3f &from, const Vector3f &to) {
  return anyUp(Eigen::Quaternionf::FromTwoVectors(from, to) * up, to);
}

// The handle of `at` towards `next`, as a centripetal Catmull-Rom spline has
// it: no loops or cusps between points unevenly far apart.
Vector4f handleOf(const Vector4f &before, const Vector4f &at,
                  const Vector4f &next) {
  const float a = std::sqrt((at - before).head<3>().norm());
  const float b = std::sqrt((next - at).head<3>().norm());
  return (next * (a * a) - before * (b * b) + at * (b * b - a * a)) /
         (3.0f * a * (a + b));
}

// How much of `t` a share of the way from one place to the next is: they are
// `gap` metres and `span` of t apart, and gone through at the speeds of the
// two. A line that begins and ends as steeply as those say, never turning back.
float shareOf(float share, float gap, float span, float from, float to) {
  const auto slope = [&](float speed) {
    return speed * span * 3.0f > gap ? gap / (speed * span) : 3.0f;
  };
  const float a = slope(from), b = slope(to);
  const float s2 = share * share, s3 = s2 * share;
  return a * (s3 - 2.0f * s2 + share) + (3.0f * s2 - 2.0f * s3) +
         b * (s3 - s2);
}

} // namespace

PhSplinePath3d::PhSplinePath3d(PhSplineShape3d shape)
    : _shape(std::move(shape)) {
  std::vector<PhSplinePoint3d> points;
  for (const PhSplinePoint3d &point : _shape.points)
    if (points.empty() ||
        (point.position - points.back().position).norm() > kNear)
      points.push_back(point);
  const bool closed = _shape.closed;
  while (closed && points.size() > 1 &&
         (points.back().position - points.front().position).norm() <= kNear)
    points.pop_back();
  const int count = static_cast<int>(points.size());
  if (count < 2)
    return;

  std::vector<Vector4f> through;
  for (const PhSplinePoint3d &point : points) {
    through.emplace_back(point.position.x(), point.position.y(),
                         point.position.z(), point.size);
    _ups.push_back(point.up);
  }
  std::vector<PhSplineKnot<PhVector4f>> knots;
  for (const Vector4f &each : through)
    knots.emplace_back(PhVector4f(each));
  const int segments = closed ? count : count - 1;
  const auto indexOf = [&](int i) { return (i + count) % count; };
  // A corner is an end to the smoothness on either side of it.
  const auto goesOn = [&](int i) {
    return (closed || (i > 0 && i < count - 1)) && !points[indexOf(i)].corner;
  };
  for (int i = 0; i < segments; ++i) {
    const int j = indexOf(i + 1);
    const Vector4f &from = through[i], &to = through[j];
    const bool smoothFrom = goesOn(i), smoothTo = goesOn(closed ? j : i + 1);
    Vector4f out = (to - from) / 3.0f, in = (from - to) / 3.0f;
    if (smoothFrom)
      out = handleOf(through[indexOf(i - 1)], from, to);
    if (smoothTo)
      in = handleOf(through[indexOf(j + 1)], to, from);
    // An end leans the way the other one does.
    if (smoothTo && !smoothFrom)
      out = (to + in - from) * 0.5f;
    if (smoothFrom && !smoothTo)
      in = (from + out - to) * 0.5f;
    knots[i].outTangent = PhVector4f(out);
    knots[j].inTangent = PhVector4f(in);
  }
  _curve.setInterpolation(PhSplineInterpolation::Bezier);
  _curve.setClosed(closed);
  _curve.setKnots(std::move(knots));

  float distance = 0.0f;
  for (int segment = 0; segment < segments; ++segment) {
    const Vector3f chord =
        (through[indexOf(segment + 1)] - through[segment]).head<3>();
    for (int step = 0; step <= kSteps; ++step) {
      const float t = static_cast<float>(step) / kSteps;
      const Vector3f at = placeOf(_curve.evaluateSegment(segment, t));
      Vector3f front = placeOf(_curve.tangentSegment(segment, t));
      const float speed = front.norm();
      // By Simpson's rule, from the speed at both ends and between.
      if (step > 0)
        distance += (_samples.back().speed + speed +
                     4.0f * placeOf(_curve.tangentSegment(
                                        segment, t - 0.5f / kSteps))
                                .norm()) /
                    (6.0f * kSteps);
      // It stands still for a moment where a path of two points turns back.
      if (front.norm() < 1e-4f * chord.norm())
        front = chord;
      _samples.push_back({segment, t, distance, speed, PhVector3f(at),
                          PhVector3f(),
                          PhVector3f(Vector3f(front.normalized()))});
    }
  }
  if (!std::isfinite(distance)) {
    _samples.clear();
    return;
  }
  stand();

  for (int i = closed ? 0 : 1; i < segments; ++i) {
    const Sample &on = _samples[size_t(i) * (kSteps + 1)];
    const Sample &in = i > 0 ? _samples[size_t(i) * (kSteps + 1) - 1]
                             : _samples.back();
    if (on.front.dot(in.front) < 0.9999f)
      _corners.push_back(on.distance);
  }
}

// Which way up each sample is.
void PhSplinePath3d::stand() {
  const Vector3f first = _samples.front().front.toEigen();
  Vector3f up = anyUp(_ups.front().toEigen(), first);
  Vector3f front = first;
  for (Sample &sample : _samples) {
    const Vector3f next = sample.front.toEigen();
    up = carried(up, front, next);
    if (_shape.upright) {
      const Vector3f from = _ups[sample.segment].toEigen().normalized();
      const Vector3f to =
          _ups[(sample.segment + 1) % _ups.size()].toEigen().normalized();
      // Straight up it goes on as it was.
      if (const auto kept =
              squared(from * (1.0f - sample.t) + to * sample.t, next))
        up = *kept;
    }
    sample.up = PhVector3f(up);
    front = next;
  }
  if (_shape.upright || !_shape.closed)
    return;
  // Round again it is turned by some angle against how it began: each has its
  // share of that.
  const Vector3f began = _samples.front().up.toEigen();
  const Vector3f ended = carried(up, front, first);
  const float angle =
      std::atan2(ended.cross(began).dot(first), ended.dot(began));
  const float whole = length();
  for (Sample &sample : _samples)
    sample.up = PhVector3f(Vector3f(
        Eigen::AngleAxisf(angle * sample.distance / whole,
                          sample.front.toEigen()) *
        sample.up.toEigen()));
}

PhSplinePlace3d PhSplinePath3d::at(float distance, bool before) const {
  PhSplinePlace3d place;
  if (_samples.empty())
    return place;
  distance = std::clamp(distance, 0.0f, length());
  // Between two of the same segment: at the end of one and the beginning of the
  // next there is a sample of each.
  auto next = before ? std::ranges::lower_bound(_samples, distance, {},
                                                &Sample::distance)
                     : std::ranges::upper_bound(_samples, distance, {},
                                                &Sample::distance);
  if (next == _samples.begin())
    ++next;
  if (next == _samples.end())
    --next;
  const Sample &a = *(next - 1), &b = *next;
  const float gap = b.distance - a.distance;
  const float share =
      gap > 0.0f ? shareOf((distance - a.distance) / gap, gap, b.t - a.t,
                           a.speed, b.speed)
                 : 0.0f;
  const float t = std::lerp(a.t, b.t, share);

  const Vector4f here = _curve.evaluateSegment(a.segment, t).toEigen();
  const Vector4f way = _curve.tangentSegment(a.segment, t).toEigen();
  const Vector3f between =
      a.front.toEigen() * (1.0f - share) + b.front.toEigen() * share;
  const float speed = way.head<3>().norm();
  const bool moves = speed > 1e-4f * (b.position - a.position).norm() * kSteps;
  const Vector3f front = moves ? Vector3f(way.head<3>() / speed)
                               : Vector3f(between.normalized());
  const Vector3f up =
      anyUp(a.up.toEigen() * (1.0f - share) + b.up.toEigen() * share, front);
  place.position = PhVector3f(Vector3f(here.head<3>()));
  place.front = PhVector3f(front);
  place.up = PhVector3f(up);
  place.right = PhVector3f(Vector3f(up.cross(front)));
  place.size = std::max(here.w(), 0.0f);
  place.growth = moves && here.w() > 0.0f ? way.w() / speed : 0.0f;
  return place;
}

std::vector<PhVector3f> PhSplinePath3d::polyline() const {
  std::vector<PhVector3f> points;
  points.reserve(_samples.size());
  for (const Sample &sample : _samples)
    points.push_back(sample.position);
  return points;
}
