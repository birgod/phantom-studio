#include "core/PhOutlines.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>

#include <tesselator.h>

namespace PhOutlines {

namespace {

struct TessDelete {
  void operator()(TESStesselator *tess) const { tessDeleteTess(tess); }
};
using Tess = std::unique_ptr<TESStesselator, TessDelete>;

// Told which way the plane faces, or it goes by the outlines' own.
constexpr TESSreal kFront[3] = {0, 0, 1};

// It copies the points. False when there was nothing to add.
bool add(TESStesselator *tess, std::span<const Outline> outlines) {
  bool any = false;
  std::vector<TESSreal> finite;
  for (const Outline &outline : outlines) {
    finite.clear();
    for (const PhVector2f &p : outline)
      if (std::isfinite(p.x()) && std::isfinite(p.y()))
        finite.insert(finite.end(), {p.x(), p.y()});
    if (finite.size() < 6)
      continue;
    tessAddContour(tess, 2, finite.data(), 2 * sizeof(TESSreal),
                   static_cast<int>(finite.size() / 2));
    any = true;
  }
  return any;
}

std::vector<Outline> boundary(TESStesselator *tess, int rule) {
  std::vector<Outline> result;
  if (!tessTesselate(tess, rule, TESS_BOUNDARY_CONTOURS, 0, 2, kFront))
    return result;
  const TESSreal *points = tessGetVertices(tess);
  const TESSindex *ranges = tessGetElements(tess);
  for (int i = 0; i < tessGetElementCount(tess); ++i) {
    Outline outline;
    outline.reserve(static_cast<size_t>(ranges[i * 2 + 1]));
    for (int k = 0; k < ranges[i * 2 + 1]; ++k) {
      const TESSreal *p = points + (ranges[i * 2] + k) * 2;
      outline.push_back({static_cast<float>(p[0]), static_cast<float>(p[1])});
    }
    if (outline.size() >= 3)
      result.push_back(std::move(outline));
  }
  return result;
}

float cross(const PhVector2f &a, const PhVector2f &b) {
  return a.x() * b.y() - a.y() * b.x();
}
PhVector2f left(const PhVector2f &along) { return {-along.y(), along.x()}; }

// Without points on top of the one before.
Outline distinct(std::span<const PhVector2f> line, bool closed) {
  Outline result;
  for (const PhVector2f &p : line)
    if (std::isfinite(p.x()) && std::isfinite(p.y()) &&
        (result.empty() || p != result.back()))
      result.push_back(p);
  while (closed && result.size() > 1 && result.front() == result.back())
    result.pop_back();
  return result;
}

} // namespace

std::vector<Outline> enclosed(std::span<const Outline> outlines, Rule rule) {
  const Tess tess(tessNewTess(nullptr));
  if (!tess || !add(tess.get(), outlines))
    return {};
  return boundary(tess.get(), rule == Rule::NonZero ? TESS_WINDING_NONZERO
                                                    : TESS_WINDING_ODD);
}

std::vector<Outline> common(std::span<const Outline> one,
                            std::span<const Outline> other) {
  const Tess tess(tessNewTess(nullptr));
  if (!tess || !add(tess.get(), one) || !add(tess.get(), other))
    return {};
  return boundary(tess.get(), TESS_WINDING_ABS_GEQ_TWO);
}

std::vector<Outline> without(std::span<const Outline> one,
                             std::span<const Outline> other) {
  // Going round the other way it takes away what the first count for.
  std::vector<Outline> turned(other.begin(), other.end());
  for (Outline &outline : turned)
    std::ranges::reverse(outline);
  const Tess tess(tessNewTess(nullptr));
  if (!tess || !add(tess.get(), one))
    return {};
  add(tess.get(), turned);
  return boundary(tess.get(), TESS_WINDING_POSITIVE);
}

Triangles triangles(std::span<const Outline> outlines, bool even) {
  Triangles result;
  const Tess tess(tessNewTess(nullptr));
  if (!tess || !add(tess.get(), outlines))
    return result;
  // ⚠️ It turns the sides of triangles about without asking whether an outline
  // runs there, as long as both are inside.
  if (even)
    tessSetOption(tess.get(), TESS_CONSTRAINED_DELAUNAY_TRIANGULATION, 1);
  if (!tessTesselate(tess.get(), TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 2,
                     kFront))
    return result;
  const TESSreal *points = tessGetVertices(tess.get());
  result.points.reserve(static_cast<size_t>(tessGetVertexCount(tess.get())));
  for (int i = 0; i < tessGetVertexCount(tess.get()); ++i)
    result.points.push_back({static_cast<float>(points[i * 2]),
                             static_cast<float>(points[i * 2 + 1])});
  const TESSindex *made = tessGetElements(tess.get());
  result.indices.reserve(static_cast<size_t>(tessGetElementCount(tess.get())) *
                         3);
  for (int i = 0; i < tessGetElementCount(tess.get()); ++i) {
    const TESSindex *t = made + i * 3;
    if (t[0] == TESS_UNDEF || t[1] == TESS_UNDEF || t[2] == TESS_UNDEF)
      continue;
    // Nothing is left of it in single precision, and nothing open without it.
    const PhVector2f &a = result.points[static_cast<size_t>(t[0])],
                     &b = result.points[static_cast<size_t>(t[1])],
                     &c = result.points[static_cast<size_t>(t[2])];
    if (a == b || b == c || c == a)
      continue;
    for (int k = 0; k < 3; ++k)
      result.indices.push_back(static_cast<uint32_t>(t[k]));
  }
  return result;
}

Inside::Inside(std::span<const Outline> outlines) {
  constexpr float kMost = std::numeric_limits<float>::max();
  _least = {kMost, kMost};
  _most = {-kMost, -kMost};
  size_t count = 0;
  for (const Outline &outline : outlines) {
    count += outline.size();
    for (const PhVector2f &p : outline) {
      _least = {std::min(_least.x(), p.x()), std::min(_least.y(), p.y())};
      _most = {std::max(_most.x(), p.x()), std::max(_most.y(), p.y())};
    }
  }
  if (count == 0 || _most.y() <= _least.y())
    return;
  _strips.resize(std::clamp<size_t>(count / 4, 1, 4096));
  const float scale =
      static_cast<float>(_strips.size()) / (_most.y() - _least.y());
  const auto strip = [&](float y) {
    return std::min(static_cast<size_t>(std::max(y - _least.y(), 0.0f) * scale),
                    _strips.size() - 1);
  };
  for (const Outline &outline : outlines)
    for (size_t i = 0; i < outline.size(); ++i) {
      const PhVector2f &a = outline[i];
      const PhVector2f &b = outline[(i + 1) % outline.size()];
      if (a.y() == b.y())
        continue;
      for (size_t s = strip(std::min(a.y(), b.y()));
           s <= strip(std::max(a.y(), b.y())); ++s)
        _strips[s].push_back({a, b});
    }
}

bool Inside::contains(const PhVector2f &p) const {
  if (_strips.empty() || !(p.x() >= _least.x() && p.x() <= _most.x() &&
                           p.y() >= _least.y() && p.y() <= _most.y()))
    return false;
  const auto strip =
      std::min(static_cast<size_t>((p.y() - _least.y()) *
                                   (static_cast<float>(_strips.size()) /
                                    (_most.y() - _least.y()))),
               _strips.size() - 1);
  bool inside = false;
  for (const Side &side : _strips[strip]) {
    if ((side.from.y() > p.y()) == (side.to.y() > p.y()))
      continue;
    const double t =
        (double(p.y()) - side.from.y()) / (double(side.to.y()) - side.from.y());
    if (p.x() < side.from.x() + t * (double(side.to.x()) - side.from.x()))
      inside = !inside;
  }
  return inside;
}

std::vector<Outline> around(std::span<const PhVector2f> line, bool closed,
                            const Pen &pen) {
  const float half = pen.width * 0.5f;
  const Outline points = distinct(line, closed);
  if (!(half > 0.0f) || points.empty())
    return {};
  const float most = std::numbers::pi_v<float> / 4.0f;
  const float step = std::clamp(
      2.0f * std::acos(std::clamp(1.0f - pen.tolerance / half, 0.0f, 1.0f)),
      0.05f, most);
  Outline made;
  // Along a circle around `at`, from `from` on by `angle`, which is at `to`.
  const auto turned = [&](const PhVector2f &at, const PhVector2f &from,
                          const PhVector2f &to, float angle) {
    const int steps =
        std::max(1, static_cast<int>(std::ceil(std::abs(angle) / step)));
    made.push_back(at + from);
    for (int i = 1; i < steps; ++i) {
      const float a = angle * static_cast<float>(i) / static_cast<float>(steps);
      const float c = std::cos(a), s = std::sin(a);
      made.push_back({at.x() + from.x() * c - from.y() * s,
                      at.y() + from.x() * s + from.y() * c});
    }
    made.push_back(at + to);
  };
  constexpr float kHalfAround = std::numbers::pi_v<float>;

  if (points.size() == 1) {
    // A dot, where the ends make one.
    const PhVector2f &p = points.front();
    if (pen.cap == Pen::Cap::Round) {
      const PhVector2f right(half, 0.0f), left(-half, 0.0f);
      turned(p, right, left, kHalfAround);
      made.pop_back();
      turned(p, left, right, kHalfAround);
      made.pop_back();
    } else if (pen.cap == Pen::Cap::Square) {
      made = {p + PhVector2f(-half, -half), p + PhVector2f(half, -half),
              p + PhVector2f(half, half), p + PhVector2f(-half, half)};
    } else {
      return {};
    }
    return {std::move(made)};
  }

  const size_t sides = closed ? points.size() : points.size() - 1;
  std::vector<PhVector2f> ways(sides);
  std::vector<float> lengths(sides);
  for (size_t i = 0; i < sides; ++i) {
    const PhVector2f along(points[(i + 1) % points.size()] - points[i]);
    lengths[i] = along.norm();
    ways[i] = PhVector2f(along * (1.0f / lengths[i]));
  }
  // Around the corner at a point, `in` before it and `out` after it, on the
  // right side of the way there, which turns to the left by `turn`.
  const auto corner = [&](const PhVector2f &at, const PhVector2f &in,
                          const PhVector2f &out, float turn, float shortest) {
    const PhVector2f from(left(in) * -half), to(left(out) * -half);
    if (in == out) {
      made.push_back(at + from);
      return;
    }
    const float longer = 1.0f / std::max(std::cos(turn * 0.5f), 1e-4f);
    // Where the two sides meet.
    const auto meet = [&] {
      const PhVector2f middle(from + to);
      made.push_back(
          at + middle * (half * longer / std::max(middle.norm(), 1e-12f)));
    };
    if (turn < 0.0f) {
      // On the inner side they cross, if both are long enough. If not, they go
      // by the corner itself, and what is behind them is covered twice.
      // ⚠️ The tangent of half of all the way back is any number, also one
      // below 0.
      if (turn > -3.0f && half * std::tan(-turn * 0.5f) < shortest * 0.5f)
        meet();
      else
        made.insert(made.end(), {at + from, at, at + to});
    } else if (pen.join == Pen::Join::Round && turn > step) {
      turned(at, from, to, turn);
    } else if (pen.join != Pen::Join::Bevel && longer <= pen.miterLimit) {
      // Points of a curve turn by a little, and then a corner is as good.
      meet();
    } else {
      made.insert(made.end(), {at + from, at + to});
    }
  };
  // There on the one side and back on the other.
  std::vector<Outline> result;
  for (const bool back : {false, true}) {
    const auto way = [&](size_t i) {
      return back ? PhVector2f(ways[i] * -1.0f) : ways[i];
    };
    for (size_t k = closed ? 0 : 1; k < sides; ++k) {
      const size_t i = back ? sides - k : k; // of a closed one also `sides`
      const size_t before = (i + sides - 1) % sides, after = i % sides;
      // Asked once for both sides: of a line that goes straight back one has to
      // be the outer one, and which one is a matter of rounding.
      const float turn = std::atan2(cross(ways[before], ways[after]),
                                    ways[before].dot(ways[after]));
      corner(points[after], way(back ? after : before),
             way(back ? before : after), back ? -turn : turn,
             std::min(lengths[before], lengths[after]));
    }
    if (closed) {
      result.push_back(std::move(made));
      made.clear();
      continue;
    }
    const PhVector2f &end = back ? points.front() : points.back();
    const PhVector2f along = way(back ? 0 : sides - 1);
    const PhVector2f off(left(along) * half);
    if (pen.cap == Pen::Cap::Round) {
      turned(end, PhVector2f(off * -1.0f), off, kHalfAround);
    } else {
      const PhVector2f on(along * (pen.cap == Pen::Cap::Square ? half : 0.0f));
      made.insert(made.end(), {end + on - off, end + on + off});
    }
  }
  if (!closed)
    result.push_back(std::move(made));
  return result;
}

std::vector<Outline> stroke(std::span<const PhVector2f> line, bool closed,
                            const Pen &pen) {
  return enclosed(around(line, closed, pen));
}

std::vector<Outline> grown(std::span<const Outline> outlines, float by,
                           const Pen &pen) {
  if (!std::isfinite(by) || by == 0.0f)
    return {outlines.begin(), outlines.end()};
  const float off = std::clamp(1.0f - pen.tolerance / std::abs(by), 0.0f, 1.0f);
  const float step = std::clamp(2.0f * std::acos(off), 0.05f,
                                std::numbers::pi_v<float> / 4.0f);
  // Every side moved out, and joined to the next. Where they cross, what lies
  // behind goes round the other way or not at all, and is not taken.
  std::vector<Outline> moved;
  for (const Outline &outline : outlines) {
    const Outline points = distinct(outline, true);
    const size_t count = points.size();
    if (count < 3)
      continue;
    std::vector<PhVector2f> ways(count);
    for (size_t i = 0; i < count; ++i) {
      const PhVector2f along(points[(i + 1) % count] - points[i]);
      ways[i] = PhVector2f(along * (1.0f / along.norm()));
    }
    Outline made;
    made.reserve(count * 2);
    for (size_t i = 0; i < count; ++i) {
      const PhVector2f &in = ways[(i + count - 1) % count], &out = ways[i],
                       &at = points[i];
      const PhVector2f from(left(in) * -by), to(left(out) * -by);
      const float turn = std::atan2(cross(in, out), in.dot(out));
      const bool open = (turn > 0.0f) == (by > 0.0f);
      const float longer = 1.0f / std::max(std::cos(turn * 0.5f), 1e-4f);
      // Points of a curve turn by a little.
      const bool little = std::abs(turn) <= std::min(step, 0.2f);
      if (little ||
          (open && pen.join == Pen::Join::Miter && longer <= pen.miterLimit)) {
        const PhVector2f middle(from + to);
        made.push_back(at + middle * (std::abs(by) * longer /
                                      std::max(middle.norm(), 1e-12f)));
        continue;
      }
      made.push_back(at + from);
      if (!open) {
        made.push_back(at);
      } else if (pen.join == Pen::Join::Round) {
        const int steps =
            std::max(1, static_cast<int>(std::ceil(std::abs(turn) / step)));
        for (int k = 1; k < steps; ++k) {
          const float a =
              turn * static_cast<float>(k) / static_cast<float>(steps);
          const float c = std::cos(a), s = std::sin(a);
          made.push_back({at.x() + from.x() * c - from.y() * s,
                          at.y() + from.x() * s + from.y() * c});
        }
      }
      made.push_back(at + to);
    }
    moved.push_back(std::move(made));
  }
  const Tess tess(tessNewTess(nullptr));
  if (!tess || !add(tess.get(), moved))
    return {};
  return boundary(tess.get(), TESS_WINDING_POSITIVE);
}

std::vector<Outline> dashed(std::span<const PhVector2f> line, bool closed,
                            std::span<const float> lengths, float offset) {
  Outline points = distinct(line, closed);
  if (closed && points.size() > 1)
    points.push_back(points.front());
  float total = 0.0f, whole = 0.0f;
  for (const float length : lengths)
    total += std::max(length, 0.0f);
  for (size_t i = 1; i < points.size(); ++i)
    whole += PhVector2f(points[i] - points[i - 1]).norm();
  // More than anybody could tell apart, or none at all.
  constexpr float kMostPieces = 20000.0f;
  if (!(total > 0.0f) || points.size() < 2 ||
      whole / total * static_cast<float>(lengths.size()) > kMostPieces)
    return {points};

  // An odd number of them goes round twice, drawn and left out the other way.
  size_t at = 0;
  const auto lengthAt = [&](size_t i) {
    return std::max(lengths[i % lengths.size()], 0.0f);
  };
  float left = std::fmod(offset, total * 2.0f);
  if (left < 0.0f)
    left += total * 2.0f;
  // One of no length is a dot where it is drawn, the first one too.
  while (left >= lengthAt(at) && at < lengths.size() * 2 &&
         !(left == 0.0f && at % 2 == 0)) {
    left -= lengthAt(at);
    ++at;
  }
  left = lengthAt(at) - left;

  std::vector<Outline> result;
  Outline piece;
  bool drawn = at % 2 == 0;
  if (drawn)
    piece.push_back(points.front());
  for (size_t i = 1; i < points.size(); ++i) {
    PhVector2f from = points[i - 1];
    const PhVector2f to = points[i];
    float length = PhVector2f(to - from).norm();
    while (length > left) {
      from = PhVector2f(from + (to - from) * (left / length));
      length -= left;
      if (drawn) {
        piece.push_back(from);
        result.push_back(std::move(piece));
      }
      piece.clear();
      drawn = !drawn;
      if (drawn)
        piece.push_back(from);
      left = lengthAt(++at);
    }
    left -= length;
    if (drawn)
      piece.push_back(to);
  }
  if (drawn && piece.size() > 1)
    result.push_back(std::move(piece));
  return result;
}

} // namespace PhOutlines
