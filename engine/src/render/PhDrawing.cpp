#include "render/PhDrawing.hpp"

#include "math/PhSpline.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPaintMesh.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <span>
#include <utility>

namespace {

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

bool isFinite(const PhVector2f &v) {
  return std::isfinite(v.x()) && std::isfinite(v.y());
}

PhVector2f turned(const PhVector2f &v, float degrees) {
  if (degrees == 0.0f)
    return v;
  const float c = std::cos(degrees * kRadian), s = std::sin(degrees * kRadian);
  return {v.x() * c - v.y() * s, v.x() * s + v.y() * c};
}

bool isFiniteColor(const PhColor &c) {
  return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) &&
         std::isfinite(c.a);
}

PhVector2f between(const PhVector2f &a, const PhVector2f &b, float at) {
  return {std::lerp(a.x(), b.x(), at), std::lerp(a.y(), b.y(), at)};
}
PhColor between(const PhColor &a, const PhColor &b, float at) {
  return {std::lerp(a.r, b.r, at), std::lerp(a.g, b.g, at),
          std::lerp(a.b, b.b, at), std::lerp(a.a, b.a, at)};
}

// A line without a break. A closed one ends with its first point again.
struct Path {
  std::vector<PhVector2f> points;
  std::vector<float> widths;   // one each, or none
  std::vector<PhColor> colors; // the same

  void add(const Path &other, size_t i) {
    points.push_back(other.points[i]);
    if (!other.widths.empty())
      widths.push_back(other.widths[i]);
    if (!other.colors.empty())
      colors.push_back(other.colors[i]);
  }
  // `at` of the way from a point to the next.
  void addBetween(const Path &other, size_t i, float at) {
    points.push_back(between(other.points[i], other.points[i + 1], at));
    addLooks(other, i, at);
  }
  void addLooks(const Path &other, size_t i, float at) {
    if (!other.widths.empty())
      widths.push_back(std::lerp(other.widths[i], other.widths[i + 1], at));
    if (!other.colors.empty())
      colors.push_back(between(other.colors[i], other.colors[i + 1], at));
  }
};

// A curve through all of them, with as many points as it takes to look like
// one: more where it bends.
Path curveThrough(const Path &path, bool closed) {
  const size_t count = path.points.size();
  if (count < 3)
    return path;
  PhSpline2f spline;
  std::vector<PhSplineKnot2f> knots;
  knots.reserve(count);
  for (size_t i = 0; i + (closed ? 1 : 0) < count; ++i)
    knots.emplace_back(path.points[i]);
  spline.setKnots(std::move(knots));
  spline.setClosed(closed);
  spline.setInterpolation(PhSplineInterpolation::CatmullRom);

  Path curve;
  for (size_t i = 0; i + 1 < count; ++i) {
    const int segment = static_cast<int>(i);
    const PhVector2f chord(path.points[i + 1] - path.points[i]);
    const auto angleTo = [&](const PhVector2f &way) {
      return std::abs(std::atan2(chord.x() * way.y() - chord.y() * way.x(),
                                 chord.x() * way.x() + chord.y() * way.y()));
    };
    // How far a piece of a curve is off its chord goes by the angle it turns
    // and the square of the pieces: this is a two thousandth of the segment.
    const float turn = angleTo(spline.tangentSegment(segment, 0.0f)) +
                       angleTo(spline.tangentSegment(segment, 1.0f));
    const int steps = std::clamp(
        static_cast<int>(std::ceil(std::sqrt(turn * 250.0f))), 1, 64);
    curve.add(path, i);
    for (int step = 1; step < steps; ++step) {
      const float at = static_cast<float>(step) / static_cast<float>(steps);
      curve.points.push_back(spline.evaluateSegment(segment, at));
      curve.addLooks(path, i, at);
    }
  }
  curve.add(path, count - 1);
  return curve;
}

// What is between two distances along a path, given that of each point.
void addPart(Path &out, const Path &path, std::span<const float> distances,
             float from, float to) {
  const auto place = [&](float distance) {
    const auto after = std::ranges::upper_bound(distances, distance);
    const auto next =
        std::clamp<size_t>(static_cast<size_t>(after - distances.begin()), 1,
                           distances.size() - 1);
    const float length = distances[next] - distances[next - 1];
    out.addBetween(
        path, next - 1,
        length > 0.0f
            ? std::clamp((distance - distances[next - 1]) / length, 0.0f, 1.0f)
            : 0.0f);
    return next;
  };
  for (size_t i = place(from); i < distances.size() && distances[i] < to; ++i)
    if (distances[i] > from)
      out.add(path, i);
  place(to);
}

} // namespace

void PhDrawing::clear() {
  _parts.clear();
  _open.clear();
  _count = 0;
  _at = {0.0f, 0.0f};
  _turn = 0.0f;
  _scale = 1.0f;
}

void PhDrawing::place(const PhVector2f &at, float turn, float scale) {
  if (!isFinite(at) || !std::isfinite(turn) || !std::isfinite(scale))
    return;
  _at = at;
  _turn = turn;
  _scale = std::abs(scale);
}

void PhDrawing::add(Mark mark) {
  using Kind = Mark::Kind;
  if (!isFinite(mark.at) || !isFinite(mark.half) || !std::isfinite(mark.turn) ||
      !std::isfinite(mark.width) || !std::isfinite(mark.corner) ||
      !std::isfinite(mark.from) || !std::isfinite(mark.to) ||
      !std::isfinite(mark.height) ||
      !(mark.colors.empty()
            ? mark.color.a > 0.0f
            : std::ranges::any_of(
                  mark.colors, [](const PhColor &c) { return c.a > 0.0f; })) ||
      !std::ranges::all_of(mark.points, isFinite))
    return;
  const bool sized = mark.kind == Kind::Rect || mark.kind == Kind::Round;
  if ((mark.kind == Kind::Shape && mark.points.size() < 3) ||
      (mark.kind == Kind::Band && mark.points.size() < 4) ||
      (mark.kind == Kind::Line &&
       (mark.points.empty() ||
        !(mark.widths.empty()
              ? mark.width > 0.0f
              : std::ranges::any_of(mark.widths,
                                    [](float w) { return w > 0.0f; })))) ||
      (mark.kind == Kind::Text && (mark.text.empty() || mark.height <= 0)) ||
      (sized && (mark.half.x() <= 0.0f || mark.half.y() <= 0.0f)) ||
      (mark.kind == Kind::Round && mark.from == mark.to))
    return;
  if (_at.x() != 0.0f || _at.y() != 0.0f || _turn != 0.0f || _scale != 1.0f) {
    const auto placed = [&](const PhVector2f &v) {
      const PhVector2f t = turned(v, _turn);
      return PhVector2f{_at.x() + t.x() * _scale, _at.y() + t.y() * _scale};
    };
    for (PhVector2f &point : mark.points)
      point = placed(point);
    mark.at = placed(mark.at);
    mark.turn += _turn;
    mark.half = {mark.half.x() * _scale, mark.half.y() * _scale};
    mark.width *= _scale;
    for (float &width : mark.widths)
      width *= _scale;
    mark.corner *= _scale;
    mark.height *= _scale;
  }
  _open.push_back(std::move(mark));
  ++_count;
}

void PhDrawing::add(const PhDrawing &other) {
  if (other.empty())
    return;
  seal();
  // Counted first: it may be this very one.
  const size_t parts = other._parts.size();
  _parts.reserve(_parts.size() + parts + 1);
  for (size_t i = 0; i < parts; ++i)
    _parts.push_back(other._parts[i]);
  if (!other._open.empty())
    _parts.push_back(std::make_shared<const Marks>(other._open));
  _count += other._count;
}

void PhDrawing::line(const std::vector<PhVector2f> &points, float width,
                     const PhColor &color, bool closed) {
  Pen pen;
  pen.width = width;
  pen.closed = closed;
  line(points, color, pen);
}

std::vector<PhVector2f>
PhDrawing::smoothed(const std::vector<PhVector2f> &points, bool closed) {
  if (points.size() < 3 || !std::ranges::all_of(points, isFinite))
    return points;
  Path path;
  path.points = points;
  if (closed)
    path.points.push_back(points.front());
  path = curveThrough(path, closed);
  if (closed)
    path.points.pop_back();
  return std::move(path.points);
}

void PhDrawing::line(const std::vector<PhVector2f> &points,
                     const PhColor &color, const Pen &pen) {
  const bool widths = pen.widths.size() == points.size();
  const bool colors = pen.colors.size() == points.size();

  const auto put = [&](Path path, bool flat) {
    Mark mark;
    mark.kind = Mark::Kind::Line;
    mark.color = path.colors.empty() ? color : path.colors.front();
    mark.width = pen.width;
    mark.points = std::move(path.points);
    mark.widths = std::move(path.widths);
    mark.colors = std::move(path.colors);
    mark.flat = flat;
    add(std::move(mark));
  };
  const float from = std::isfinite(pen.from) ? pen.from : 0.0f;
  const float to = std::isfinite(pen.to) ? pen.to : 1.0f;
  const bool dashed = pen.dash > 0.0f && pen.gap > 0.0f &&
                      std::isfinite(pen.dash) && std::isfinite(pen.gap);

  const auto draw = [&](Path path, bool closed) {
    if (closed)
      path.add(path, 0);
    if (pen.smooth)
      path = curveThrough(path, closed);
    const bool whole = closed ? to - from >= 1.0f : from <= 0.0f && to >= 1.0f;
    if (path.points.size() < 2 || (whole && !dashed)) {
      if (to > from)
        put(std::move(path), false);
      return;
    }

    std::vector<float> distances = {0.0f};
    distances.reserve(path.points.size());
    for (size_t i = 1; i < path.points.size(); ++i)
      distances.push_back(
          distances.back() +
          std::hypot(path.points[i].x() - path.points[i - 1].x(),
                     path.points[i].y() - path.points[i - 1].y()));
    const float length = distances.back();
    // What is seen of it. Of a closed one this may go on into another round.
    float first = std::clamp(from, 0.0f, 1.0f) * length;
    float last = std::clamp(to, 0.0f, 1.0f) * length;
    if (closed) {
      first = whole ? 0.0f : (from - std::floor(from)) * length;
      last = first + std::min(to - from, 1.0f) * length;
    }
    const auto piece = [&](float start, float end) {
      if (!(end - start > length * 1e-6f))
        return;
      if (closed && start >= length) {
        start -= length;
        end -= length;
      }
      Path part;
      addPart(part, path, distances, start, std::min(end, length));
      if (end > length)
        addPart(part, path, distances, 0.0f, end - length);
      put(std::move(part), dashed);
    };
    // More than anybody could tell apart is one line.
    constexpr float kMostPieces = 20000.0f;
    const float period = pen.dash + pen.gap;
    if (!dashed || length / period > kMostPieces) {
      piece(first, last);
      return;
    }
    const float into = std::isfinite(pen.dashOffset)
                           ? std::fmod(pen.dashOffset, period)
                           : 0.0f;
    const int begin = static_cast<int>(std::floor((first + into) / period));
    for (int i = begin;; ++i) {
      const float start = static_cast<float>(i) * period - into;
      if (start >= last)
        break;
      piece(std::max(start, first), std::min(start + pen.dash, last));
    }
  };

  Path path;
  bool broken = false;
  for (size_t i = 0; i <= points.size(); ++i) {
    if (i < points.size() && isFinite(points[i]) &&
        (!widths || std::isfinite(pen.widths[i])) &&
        (!colors || isFiniteColor(pen.colors[i]))) {
      path.points.push_back(points[i]);
      if (widths)
        path.widths.push_back(std::max(pen.widths[i], 0.0f));
      if (colors)
        path.colors.push_back(pen.colors[i]);
      continue;
    }
    broken = broken || i < points.size();
    if (path.points.empty())
      continue;
    const bool closed = pen.closed && !broken && path.points.size() > 2;
    draw(std::exchange(path, {}), closed);
  }
}

void PhDrawing::rect(const PhVector2f &middle, const PhVector2f &size,
                     const PhColor &color, float corner, float width,
                     float turn) {
  Mark mark;
  mark.kind = Mark::Kind::Rect;
  mark.color = color;
  mark.at = middle;
  mark.half = {std::abs(size.x()) * 0.5f, std::abs(size.y()) * 0.5f};
  mark.corner = std::max(0.0f, corner);
  mark.width = std::max(0.0f, width);
  mark.turn = turn;
  add(std::move(mark));
}

void PhDrawing::ellipse(const PhVector2f &middle, const PhVector2f &size,
                        const PhColor &color, float width, float turn,
                        float from, float to) {
  Mark mark;
  mark.kind = Mark::Kind::Round;
  mark.color = color;
  mark.at = middle;
  mark.half = {std::abs(size.x()) * 0.5f, std::abs(size.y()) * 0.5f};
  mark.width = std::max(0.0f, width);
  mark.turn = turn;
  mark.from = from;
  mark.to = to;
  add(std::move(mark));
}

void PhDrawing::shape(std::vector<PhVector2f> points, const PhColor &color) {
  Mark mark;
  mark.color = color;
  mark.points = std::move(points);
  add(std::move(mark));
}

void PhDrawing::text(std::string text, const PhVector2f &at, float height,
                     const PhColor &color, PhTextAlign align, float turn) {
  Mark mark;
  mark.kind = Mark::Kind::Text;
  mark.color = color;
  mark.at = at;
  mark.height = height;
  mark.text = std::move(text);
  mark.align = align;
  mark.turn = turn;
  add(std::move(mark));
}

void PhDrawing::seal() {
  if (_open.empty())
    return;
  _parts.push_back(std::make_shared<const Marks>(std::move(_open)));
  _open = {};
}

const std::vector<std::shared_ptr<const PhDrawing::Marks>> &PhDrawing::parts() {
  seal();
  return _parts;
}

void PhDrawing::dropParts(size_t count) {
  count = std::min(count, _parts.size());
  for (size_t i = 0; i < count; ++i)
    _count -= _parts[i]->size();
  _parts.erase(_parts.begin(),
               _parts.begin() + static_cast<std::ptrdiff_t>(count));
}

void PhDrawingShape::clear() {
  // Never the same twice: a renderer goes by it and by where the shape is.
  static std::atomic<uint64_t> revision{0};
  _shape.layout = PhVertexLayout2d::PosPaint;
  _shape.vertices.clear();
  _shape.indices.clear();
  _shape.revision = ++revision << 32;
}

bool PhDrawingShape::add(const PhDrawing::Marks &marks,
                         const PhFontChoice &font) {
  _shape.layout = PhVertexLayout2d::PosPaint;
  ++_shape.revision;
  for (const PhDrawing::Mark &one : marks) {
    if (_shape.indices.size() / 3 >= MostTriangles)
      return false;
    mark(one, font);
  }
  return true;
}

void PhDrawingShape::mark(const PhDrawing::Mark &mark,
                          const PhFontChoice &font) {
  using Kind = PhDrawing::Mark::Kind;
  const PhVector2f &frame = _frame.frame;
  _corners.clear();
  _triangles.clear();
  _along.clear();
  PhPaintMesh mesh(
      _corners, _triangles,
      std::clamp(std::max(_frame.pixels.x() / std::max(frame.x(), 1e-6f),
                          _frame.pixels.y() / std::max(frame.y(), 1e-6f)),
                 1e-4f, 1e6f));
  if (!mark.colors.empty())
    mesh.tellAlong(&_along);
  // Whether it was made about the origin, and is to be put in its place.
  bool centred = false;
  switch (mark.kind) {
  case Kind::Shape:
    mesh.polygon(mark.points);
    break;
  case Kind::Band:
    for (const PhVector2f &point : mark.points)
      mesh.vertex(point.x(), point.y());
    for (uint32_t i = 0; i + 3 < mark.points.size(); i += 2) {
      mesh.triangle(i, i + 1, i + 2);
      mesh.triangle(i + 1, i + 3, i + 2);
    }
    break;
  case Kind::Line:
    mesh.line(mark.points, mark.width, mark.widths, mark.flat);
    break;
  case Kind::Rect: {
    centred = true;
    const float x = mark.half.x(), y = mark.half.y();
    if (mark.width <= 0.0f) {
      mesh.rounded({-x, -y, x * 2.0f, y * 2.0f}, mark.corner);
      break;
    }
    const float r = std::min({mark.corner, x, y});
    std::vector<PhVector2f> edge;
    if (r <= 0.0f) {
      edge = {{-x, -y}, {x, -y}, {x, y}, {-x, y}};
    } else {
      constexpr float kRight = 90.0f * kRadian;
      const PhVector2f middles[4] = {
          {x - r, -y + r}, {x - r, y - r}, {-x + r, y - r}, {-x + r, -y + r}};
      for (int i = 0; i < 4; ++i)
        phAddRound(edge, middles[i], r, kRight * static_cast<float>(i - 1),
                   kRight * static_cast<float>(i), mesh.detail());
    }
    edge.push_back(edge.front());
    mesh.line(edge, mark.width);
    break;
  }
  case Kind::Round: {
    centred = true;
    const float around = std::clamp(mark.to - mark.from, -360.0f, 360.0f);
    const bool whole = std::abs(around) >= 360.0f;
    const float from = mark.from * kRadian, to = from + around * kRadian;
    const float radius = std::max(mark.half.x(), mark.half.y());
    std::vector<PhVector2f> edge;
    if (!whole && mark.width <= 0.0f)
      edge.push_back({0.0f, 0.0f});
    phAddRound(edge, {0.0f, 0.0f}, radius, from, to, mesh.detail());
    for (PhVector2f &point : edge)
      point = {point.x() * mark.half.x() / radius,
               point.y() * mark.half.y() / radius};
    if (mark.width > 0.0f)
      mesh.line(edge, mark.width);
    else
      mesh.fan(edge);
    break;
  }
  case Kind::Text:
    centred = true;
    if (font.isReady())
      mesh.textAt(font, mark.text, {0.0f, 0.0f}, mark.height, mark.align);
    break;
  }
  if (_triangles.empty())
    return;
  if (centred) {
    const float c = std::cos(mark.turn * kRadian),
                s = std::sin(mark.turn * kRadian);
    for (size_t i = 0; i < _corners.size(); i += 2) {
      const float x = _corners[i], y = _corners[i + 1];
      _corners[i] = mark.at.x() + x * c - y * s;
      _corners[i + 1] = mark.at.y() + x * s + y * c;
    }
  }
  if (_frame.clip) {
    bool out = false;
    for (size_t i = 0; i < _corners.size() && !out; i += 2)
      out = _corners[i] < 0.0f || _corners[i] > frame.x() ||
            _corners[i + 1] < 0.0f || _corners[i + 1] > frame.y();
    if (out)
      mesh.cut(0, {0.0f, 0.0f, frame.x(), frame.y()});
  }
  const auto base = _shape.vertexCount();
  const auto colorOf = [&](size_t corner) {
    if (mark.colors.empty())
      return mark.color;
    const size_t last = mark.colors.size() - 1;
    const size_t point = std::min(static_cast<size_t>(_along[corner]), last);
    return between(mark.colors[point], mark.colors[std::min(point + 1, last)],
                   _along[corner] - static_cast<float>(point));
  };
  for (size_t i = 0; i < _corners.size(); i += 2) {
    const PhColor color = colorOf(i / 2);
    _shape.vertices.insert(_shape.vertices.end(),
                           {_corners[i] / frame.x(),
                            1.0f - _corners[i + 1] / frame.y(), color.r,
                            color.g, color.b, color.a});
  }
  for (const uint32_t index : _triangles)
    _shape.indices.push_back(base + index);
}

PhByteArray PhDrawingMaterial2d::fragmentUniform(float opacity, bool,
                                                 const PhColor &tint) const {
  const float values[4] = {tint.r, tint.g, tint.b, tint.a * opacity};
  return PhByteArray(reinterpret_cast<const uint8_t *>(values), sizeof(values));
}

PH_REGISTRATION {
  PhType<PhDrawing>("Drawing")
      .module("Render")
      .typeMeta(PhMeta::Description,
                "Shapes, lines and texts, each over the ones before, as a "
                "drawing pin carries them.")
      .readOnlyProperty("count", &PhDrawing::count);
}
