#include "render/PhDrawing.hpp"

#include "font/PhFontFace.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPaintMesh.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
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
      !std::isfinite(mark.height) || !(mark.color.a > 0.0f) ||
      !std::ranges::all_of(mark.points, isFinite))
    return;
  const bool sized = mark.kind == Kind::Rect || mark.kind == Kind::Round;
  if ((mark.kind == Kind::Shape && mark.points.size() < 3) ||
      (mark.kind == Kind::Band && mark.points.size() < 4) ||
      (mark.kind == Kind::Line && (mark.points.empty() || mark.width <= 0)) ||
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
  Mark mark;
  mark.kind = Mark::Kind::Line;
  mark.color = color;
  mark.width = width;
  if (std::ranges::all_of(points, isFinite)) {
    mark.points = points;
    if (closed && points.size() > 2)
      mark.points.push_back(points.front());
    add(std::move(mark));
    return;
  }
  for (size_t i = 0; i <= points.size(); ++i) {
    if (i < points.size() && isFinite(points[i])) {
      mark.points.push_back(points[i]);
    } else if (!mark.points.empty()) {
      add(mark);
      mark.points.clear();
    }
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
                         const PhFontFace *face) {
  _shape.layout = PhVertexLayout2d::PosPaint;
  ++_shape.revision;
  for (const PhDrawing::Mark &one : marks) {
    if (_shape.indices.size() / 3 >= MostTriangles)
      return false;
    mark(one, face);
  }
  return true;
}

void PhDrawingShape::mark(const PhDrawing::Mark &mark, const PhFontFace *face) {
  using Kind = PhDrawing::Mark::Kind;
  const PhVector2f &frame = _frame.frame;
  _corners.clear();
  _triangles.clear();
  PhPaintMesh mesh(
      _corners, _triangles,
      std::clamp(std::max(_frame.pixels.x() / std::max(frame.x(), 1e-6f),
                          _frame.pixels.y() / std::max(frame.y(), 1e-6f)),
                 1e-4f, 1e6f));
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
    mesh.line(mark.points, mark.width);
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
    if (face)
      mesh.textAt(*face, mark.text, {0.0f, 0.0f}, mark.height, mark.align);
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
  for (size_t i = 0; i < _corners.size(); i += 2)
    _shape.vertices.insert(_shape.vertices.end(),
                           {_corners[i] / frame.x(),
                            1.0f - _corners[i + 1] / frame.y(), mark.color.r,
                            mark.color.g, mark.color.b, mark.color.a});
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
