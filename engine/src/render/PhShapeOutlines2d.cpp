#include "render/PhShapeOutlines2d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// `along` of the way round from the top, clockwise, `out` as far from the
// middle as the ellipse.
PhVector2f onEllipse(const PhVector2f &size, float along, float out) {
  const float turn = along * 2.0f * kPi;
  return {size.x() * 0.5f * (1.0f + out * std::sin(turn)),
          size.y() * 0.5f * (1.0f + out * std::cos(turn))};
}

// A corner as a part of a circle, from one of its sides to the other.
struct Arc {
  PhVector2f from, to;
  PhVector2f middle;
  float sweep = 0.0f; // counterclockwise; 0 where it is a corner still
};

Arc arcAt(const PhVector2f &before, const PhVector2f &at,
          const PhVector2f &after, float radius) {
  const PhVector2f in(at - before), out(after - at);
  const float inLength = in.norm(), outLength = out.norm();
  Arc arc{at, at, at, 0.0f};
  if (!(radius > 0.0f) || !(inLength > 0.0f) || !(outLength > 0.0f))
    return arc;
  const PhVector2f u(in * (1.0f / inLength)), v(out * (1.0f / outLength));
  const float turn = std::atan2(u.x() * v.y() - u.y() * v.x(), u.dot(v));
  const float half = std::tan(std::abs(turn) * 0.5f);
  if (half < 1e-4f || half > 1e4f) // straight on, or back again
    return arc;
  // A side is shared by the corners at its ends.
  const float cut =
      std::min({radius * half, inLength * 0.5f, outLength * 0.5f});
  arc.from = at - u * cut;
  arc.to = at + v * cut;
  const float side = turn > 0.0f ? cut / half : -cut / half;
  arc.middle = arc.from + PhVector2f(-u.y(), u.x()) * side;
  arc.sweep = turn;
  return arc;
}

void addArc(PhVectorPath &path, const Arc &arc) {
  if (arc.sweep == 0.0f)
    return;
  // One curve is a quarter of a circle at most.
  const int pieces = std::abs(arc.sweep) > kPi * 0.5f + 1e-3f ? 2 : 1;
  const float step = arc.sweep / static_cast<float>(pieces);
  const float reach = 4.0f / 3.0f * std::tan(step * 0.25f);
  const float c = std::cos(step), s = std::sin(step);
  PhVector2f from(arc.from - arc.middle);
  for (int i = 1; i <= pieces; ++i) {
    const PhVector2f to(from.x() * c - from.y() * s,
                        from.x() * s + from.y() * c);
    path.cubicTo(arc.middle + from + PhVector2f(-from.y(), from.x()) * reach,
                 arc.middle + to - PhVector2f(-to.y(), to.x()) * reach,
                 i == pieces ? arc.to : PhVector2f(arc.middle + to));
    from = to;
  }
}

} // namespace

PhVectorPath PhShapeOutlines2d::rounded(std::span<const PhVector2f> corners,
                                        float radius) {
  PhVectorPath path;
  const size_t count = corners.size();
  if (count < 3)
    return path;
  const auto arc = [&](size_t i) {
    return arcAt(corners[(i + count - 1) % count], corners[i],
                 corners[(i + 1) % count], radius);
  };
  const Arc first = arc(0);
  path.moveTo(first.to);
  PhVector2f at = first.to;
  const auto lineTo = [&](const PhVector2f &to) {
    if (PhVector2f(to - at).norm() > 1e-4f)
      path.lineTo(to);
  };
  for (size_t i = 1; i < count; ++i) {
    const Arc next = arc(i);
    lineTo(next.from);
    addArc(path, next);
    at = next.to;
  }
  if (first.sweep != 0.0f) {
    lineTo(first.from);
    addArc(path, first);
  }
  return path.close();
}

PhVectorPath PhShapeOutlines2d::rectangle(const PhVector2f &size,
                                          float corner) {
  const PhVector2f corners[] = {
      {0.0f, size.y()}, size, {size.x(), 0.0f}, {0.0f, 0.0f}};
  return rounded(corners, corner);
}

PhVectorPath PhShapeOutlines2d::ellipse(const PhVector2f &size) {
  // The one there goes from the right to where Y is more.
  PhVectorPath path = PhVectorPath::ellipse({0.5f, 0.5f}, {0.5f, 0.5f});
  for (PhVector2f &point : path.points)
    point = {point.y() * size.x(), point.x() * size.y()};
  return path;
}

PhVectorPath PhShapeOutlines2d::polygon(const PhVector2f &size, int corners,
                                        float corner) {
  std::vector<PhVector2f> all;
  for (int i = 0; i < corners; ++i)
    all.push_back(onEllipse(
        size, static_cast<float>(i) / static_cast<float>(corners), 1.0f));
  return rounded(all, corner);
}

PhVectorPath PhShapeOutlines2d::star(const PhVector2f &size, int points,
                                     float inner, float corner) {
  std::vector<PhVector2f> all;
  for (int i = 0; i < points * 2; ++i)
    all.push_back(
        onEllipse(size, static_cast<float>(i) / static_cast<float>(points * 2),
                  i % 2 ? inner : 1.0f));
  return rounded(all, corner);
}
