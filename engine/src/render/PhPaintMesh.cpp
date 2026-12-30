#include "render/PhPaintMesh.hpp"

#include "core/PhOutlines.hpp"
#include "font/PhFontFace.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <tuple>
#include <utility>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Whether it goes round once, and never back on itself.
bool isConvex(const std::vector<PhVector2f> &points) {
  float turned = 0.0f;
  bool left = false, right = false;
  const size_t count = points.size();
  for (size_t i = 0; i < count; ++i) {
    const PhVector2f &a = points[i], &b = points[(i + 1) % count],
                     &c = points[(i + 2) % count];
    const float x0 = b.x() - a.x(), y0 = b.y() - a.y();
    const float x1 = c.x() - b.x(), y1 = c.y() - b.y();
    const float turn = std::atan2(x0 * y1 - y0 * x1, x0 * x1 + y0 * y1);
    left = left || turn < -1e-4f;
    right = right || turn > 1e-4f;
    if (left && right)
      return false;
    turned += std::abs(turn);
  }
  return turned < 2.0f * kPi + 0.1f;
}

} // namespace

void phAddRound(std::vector<PhVector2f> &out, const PhVector2f &center,
                float radius, float from, float to, float detail) {
  const int steps = std::clamp(
      static_cast<int>(std::ceil(std::min(
          std::abs(to - from) * std::sqrt(radius * detail) * 1.5f, 96.0f))),
      2, 96);
  for (int i = 0; i <= steps; ++i) {
    const float at =
        from + (to - from) * static_cast<float>(i) / static_cast<float>(steps);
    out.push_back({center.x() + std::cos(at) * radius,
                   center.y() + std::sin(at) * radius});
  }
}

uint32_t PhPaintMesh::vertex(float x, float y) {
  _vertices.push_back(x);
  _vertices.push_back(y);
  if (_along)
    _along->push_back(_at);
  return static_cast<uint32_t>(_vertices.size() / 2 - 1);
}
void PhPaintMesh::triangle(uint32_t a, uint32_t b, uint32_t c) {
  _indices.insert(_indices.end(), {a, b, c});
}

void PhPaintMesh::cut(size_t first, const PhRectf &rect) {
  const float x0 = rect.x(), y0 = rect.y(), x1 = x0 + rect.width(),
              y1 = y0 + rect.height();
  // How far inside of each side.
  const auto inside = [&](const PhVector2f &p, int side) {
    return side == 0   ? p.x() - x0
           : side == 1 ? x1 - p.x()
           : side == 2 ? p.y() - y0
                       : y1 - p.y();
  };
  const std::vector<uint32_t> all(_indices.begin() +
                                      static_cast<std::ptrdiff_t>(first * 3),
                                  _indices.end());
  _indices.resize(first * 3);
  struct Corner {
    PhVector2f place;
    float along;
  };
  std::vector<Corner> shape, next;
  for (size_t i = 0; i + 2 < all.size(); i += 3) {
    shape.clear();
    for (size_t k = 0; k < 3; ++k)
      shape.push_back(
          {{_vertices[all[i + k] * 2], _vertices[all[i + k] * 2 + 1]},
           _along ? (*_along)[all[i + k]] : 0.0f});
    bool whole = true;
    for (int side = 0; side < 4 && !shape.empty(); ++side) {
      if (std::ranges::all_of(shape, [&](const Corner &p) {
            return inside(p.place, side) >= 0.0f;
          }))
        continue;
      whole = false;
      next.clear();
      for (size_t k = 0; k < shape.size(); ++k) {
        const PhVector2f &a = shape[k].place;
        const PhVector2f &b = shape[(k + 1) % shape.size()].place;
        const float da = inside(a, side), db = inside(b, side);
        if (da >= 0.0f)
          next.push_back(shape[k]);
        if ((da < 0.0f) != (db < 0.0f)) {
          const float at = da / (da - db);
          next.push_back(
              {{a.x() + (b.x() - a.x()) * at, a.y() + (b.y() - a.y()) * at},
               std::lerp(shape[k].along, shape[(k + 1) % shape.size()].along,
                         at)});
        }
      }
      shape.swap(next);
    }
    if (whole) {
      triangle(all[i], all[i + 1], all[i + 2]);
      continue;
    }
    const auto base = static_cast<uint32_t>(_vertices.size() / 2);
    for (const Corner &corner : shape) {
      _at = corner.along;
      vertex(corner.place.x(), corner.place.y());
    }
    for (uint32_t k = 2; k < shape.size(); ++k)
      triangle(base, base + k - 1, base + k);
  }
}

void PhPaintMesh::fan(const std::vector<PhVector2f> &points) {
  if (points.size() < 3)
    return;
  const uint32_t first = vertex(points[0].x(), points[0].y());
  uint32_t last = vertex(points[1].x(), points[1].y());
  for (size_t i = 2; i < points.size(); ++i) {
    const uint32_t next = vertex(points[i].x(), points[i].y());
    triangle(first, last, next);
    last = next;
  }
}

void PhPaintMesh::polygon(const std::vector<PhVector2f> &points) {
  if (points.size() < 3)
    return;
  if (isConvex(points)) {
    fan(points);
    return;
  }
  const PhOutlines::Triangles made =
      PhOutlines::triangles(std::span(&points, 1), false);
  const auto base = static_cast<uint32_t>(_vertices.size() / 2);
  for (const PhVector2f &point : made.points)
    vertex(point.x(), point.y());
  for (const uint32_t index : made.indices)
    _indices.push_back(base + index);
}

void PhPaintMesh::rounded(const PhRectf &r, float radius) {
  radius = std::clamp(radius, 0.0f, std::min(r.width(), r.height()) * 0.5f);
  const float x0 = r.x(), y0 = r.y(), x1 = x0 + r.width(), y1 = y0 + r.height();
  std::vector<PhVector2f> points;
  if (radius * _detail < 0.5f) {
    points = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
  } else {
    phAddRound(points, {x0 + radius, y0 + radius}, radius, -kPi, -kPi * 0.5f,
               _detail);
    phAddRound(points, {x1 - radius, y0 + radius}, radius, -kPi * 0.5f, 0.0f,
               _detail);
    phAddRound(points, {x1 - radius, y1 - radius}, radius, 0.0f, kPi * 0.5f,
               _detail);
    phAddRound(points, {x0 + radius, y1 - radius}, radius, kPi * 0.5f, kPi,
               _detail);
  }
  fan(points);
}

void PhPaintMesh::line(const std::vector<PhVector2f> &points, float width,
                       std::span<const float> widths, bool flat) {
  std::vector<PhVector2f> path;
  std::vector<size_t> from; // which of `points` each is
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f &p = points[i];
    if (!path.empty() && std::hypot(p.x() - path.back().x(),
                                    p.y() - path.back().y()) <= 1e-3f / _detail)
      continue;
    path.push_back(p);
    from.push_back(i);
  }
  if (path.empty())
    return;
  const auto halfAt = [&](size_t i) {
    return (from[i] < widths.size() ? widths[from[i]] : width) * 0.5f;
  };
  _at = 0.0f;
  if (path.size() == 1) {
    std::vector<PhVector2f> dot;
    if (!flat)
      phAddRound(dot, path[0], halfAt(0), 0.0f, 2.0f * kPi, _detail);
    fan(dot);
    return;
  }
  const bool closed =
      path.size() > 3 &&
      std::hypot(path.front().x() - path.back().x(),
                 path.front().y() - path.back().y()) <= 1e-3f / _detail;
  const auto direction = [&](size_t i) {
    const float dx = path[i + 1].x() - path[i].x();
    const float dy = path[i + 1].y() - path[i].y();
    const float length = std::hypot(dx, dy);
    return PhVector2f{dx / length, dy / length};
  };
  uint32_t left = 0, right = 0;
  for (size_t i = 0; i < path.size(); ++i) {
    const PhVector2f before = direction(i > 0    ? i - 1
                                        : closed ? path.size() - 2
                                                 : 0);
    const PhVector2f after = direction(i + 1 < path.size() ? i
                                       : closed            ? 0
                                                           : i - 1);
    const PhVector2f &at = path[i];
    const float half = halfAt(i);
    _at = static_cast<float>(from[i]);
    const auto across = [&](const PhVector2f &normal, float reach) {
      return std::pair(
          vertex(at.x() + normal.x() * reach, at.y() + normal.y() * reach),
          vertex(at.x() - normal.x() * reach, at.y() - normal.y() * reach));
    };
    const auto reachTo = [&](const std::pair<uint32_t, uint32_t> &to) {
      if (i > 0) {
        triangle(left, right, to.first);
        triangle(right, to.second, to.first);
      }
      std::tie(left, right) = to;
    };
    PhVector2f normal{-(before.y() + after.y()), before.x() + after.x()};
    const float length = std::hypot(normal.x(), normal.y());
    if (length >= 1.0f) {
      // Half the angle between the two: |sum| = 2 cos of it.
      reachTo(across({normal.x() / length, normal.y() / length},
                     half / (length * 0.5f)));
      continue;
    }
    // ⚠️ A sharp one, back almost the way it came. What lies between the two
    // ways lies along them there, and a line to it would come out with no width
    // at all: a wave that goes up and down at every pixel would not be seen.
    // Each way ends as wide as it is, and what is open between them is closed.
    const auto end = across({-before.y(), before.x()}, half);
    reachTo(end);
    if (i + 1 == path.size() && !closed)
      continue;
    const auto next = across({-after.y(), after.x()}, half);
    const bool isLeft = before.x() * after.y() - before.y() * after.x() > 0.0f;
    const uint32_t middle = vertex(at.x(), at.y());
    triangle(middle, isLeft ? end.second : end.first,
             isLeft ? next.second : next.first);
    std::tie(left, right) = next;
  }
  if (closed || flat)
    return;
  const auto cap = [&](size_t i, const PhVector2f &away) {
    const PhVector2f &at = path[i];
    const float half = halfAt(i);
    if (half * _detail < 1.0f)
      return;
    _at = static_cast<float>(from[i]);
    const float angle = std::atan2(away.y(), away.x());
    std::vector<PhVector2f> round;
    phAddRound(round, at, half, angle - kPi * 0.5f, angle + kPi * 0.5f,
               _detail);
    fan(round);
  };
  const PhVector2f first = direction(0);
  cap(0, {-first.x(), -first.y()});
  cap(path.size() - 1, direction(path.size() - 2));
}

void PhPaintMesh::text(const PhFontChoice &font, const std::string &text,
                       const PhRectf &rect, float height, PhTextAlign align) {
  const PhTextLayout layout = phLayoutText(font, text);
  if (layout.glyphs.empty() || layout.width <= 0.0f)
    return;
  float size = height;
  if (layout.width * size > rect.width())
    size = rect.width() / layout.width;
  const float over = rect.width() - layout.width * size;
  const float x = rect.x() + (align == PhTextAlign::Left     ? 0.0f
                              : align == PhTextAlign::Center ? over * 0.5f
                                                             : over);
  const PhFontMetrics &metrics = font.face->metrics();
  const float baseline = rect.y() + rect.height() * 0.5f +
                         (metrics.ascent + metrics.descent) * 0.5f * size;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const PhGlyphMesh &mesh =
        layout.faceOf(glyph, *font.face).glyphMesh(glyph.glyph);
    const auto base = static_cast<uint32_t>(_vertices.size() / 2);
    for (const PhVector2f &v : mesh.vertices) {
      const PhVector2f p = glyph.placeOf(v);
      vertex(x + p.x() * size, baseline - p.y() * size);
    }
    for (const uint32_t index : mesh.indices)
      _indices.push_back(base + index);
  }
}

void PhPaintMesh::textAt(const PhFontChoice &font, const std::string &text,
                         const PhVector2f &at, float height,
                         PhTextAlign align) {
  const PhTextLayout layout = phLayoutText(font, text, align);
  if (layout.glyphs.empty())
    return;
  const PhFontMetrics &metrics = font.face->metrics();
  const float middle =
      (metrics.ascent + metrics.descent + layout.lastBaseline) * 0.5f;
  const float left = align == PhTextAlign::Left     ? 0.0f
                     : align == PhTextAlign::Center ? layout.width * -0.5f
                                                    : -layout.width;
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const PhGlyphMesh &mesh =
        layout.faceOf(glyph, *font.face).glyphMesh(glyph.glyph);
    const auto base = static_cast<uint32_t>(_vertices.size() / 2);
    for (const PhVector2f &v : mesh.vertices) {
      const PhVector2f p = glyph.placeOf(v);
      vertex(at.x() + (left + p.x()) * height,
             at.y() - (p.y() - middle) * height);
    }
    for (const uint32_t index : mesh.indices)
      _indices.push_back(base + index);
  }
}
