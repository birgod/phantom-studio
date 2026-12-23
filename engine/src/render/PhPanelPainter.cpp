#include "render/PhPanelPainter.hpp"

#include "font/PhFontFace.hpp"
#include "font/PhFontSystem.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "render/PhTextMaterial2d.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>

#include <nlohmann/json.hpp>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// How many corners an arc of `radius` pixels needs to look round.
int roundSteps(float radius, float angle) {
  return std::clamp(
      static_cast<int>(std::ceil(std::abs(angle) * std::sqrt(radius) * 1.5f)),
      2, 96);
}

void addRound(std::vector<PhVector2f> &out, const PhVector2f &center,
              float radius, float from, float to) {
  const int steps = roundSteps(radius, to - from);
  for (int i = 0; i <= steps; ++i) {
    const float at =
        from + (to - from) * static_cast<float>(i) / static_cast<float>(steps);
    out.push_back({center.x() + std::cos(at) * radius,
                   center.y() + std::sin(at) * radius});
  }
}

class Mesh {
private:
  std::vector<float> &_vertices;
  std::vector<uint32_t> &_indices;

public:
  explicit Mesh(PhShape2d &shape)
      : _vertices(shape.vertices), _indices(shape.indices) {}

  uint32_t vertex(float x, float y) {
    _vertices.push_back(x);
    _vertices.push_back(y);
    return static_cast<uint32_t>(_vertices.size() / 2 - 1);
  }
  void triangle(uint32_t a, uint32_t b, uint32_t c) {
    _indices.insert(_indices.end(), {a, b, c});
  }
  size_t triangles() const { return _indices.size() / 3; }
  // Cuts off what is outside of `rect` of the triangles from `first` on.
  void cut(size_t first, const PhRectf &rect) {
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
    std::vector<PhVector2f> shape, next;
    for (size_t i = 0; i + 2 < all.size(); i += 3) {
      shape.clear();
      for (size_t k = 0; k < 3; ++k)
        shape.push_back(
            {_vertices[all[i + k] * 2], _vertices[all[i + k] * 2 + 1]});
      bool whole = true;
      for (int side = 0; side < 4 && !shape.empty(); ++side) {
        if (std::ranges::all_of(shape, [&](const PhVector2f &p) {
              return inside(p, side) >= 0.0f;
            }))
          continue;
        whole = false;
        next.clear();
        for (size_t k = 0; k < shape.size(); ++k) {
          const PhVector2f &a = shape[k];
          const PhVector2f &b = shape[(k + 1) % shape.size()];
          const float da = inside(a, side), db = inside(b, side);
          if (da >= 0.0f)
            next.push_back(a);
          if ((da < 0.0f) != (db < 0.0f)) {
            const float at = da / (da - db);
            next.push_back(
                {a.x() + (b.x() - a.x()) * at, a.y() + (b.y() - a.y()) * at});
          }
        }
        shape.swap(next);
      }
      if (whole)
        triangle(all[i], all[i + 1], all[i + 2]);
      else
        fan(shape);
    }
  }
  // One that bulges nowhere inwards.
  void fan(const std::vector<PhVector2f> &points) {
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
  void rounded(const PhRectf &r, float radius) {
    radius = std::clamp(radius, 0.0f, std::min(r.width(), r.height()) * 0.5f);
    const float x0 = r.x(), y0 = r.y(), x1 = x0 + r.width(),
                y1 = y0 + r.height();
    std::vector<PhVector2f> points;
    if (radius < 0.5f) {
      points = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    } else {
      addRound(points, {x0 + radius, y0 + radius}, radius, -kPi, -kPi * 0.5f);
      addRound(points, {x1 - radius, y0 + radius}, radius, -kPi * 0.5f, 0.0f);
      addRound(points, {x1 - radius, y1 - radius}, radius, 0.0f, kPi * 0.5f);
      addRound(points, {x0 + radius, y1 - radius}, radius, kPi * 0.5f, kPi);
    }
    fan(points);
  }
  // Mitred where it bends, so that a line one can see through is no darker
  // there; where it turns sharply the corner is cut off.
  void line(const std::vector<PhVector2f> &points, float width) {
    const float half = width * 0.5f;
    std::vector<PhVector2f> path;
    for (const PhVector2f &p : points)
      if (path.empty() ||
          std::hypot(p.x() - path.back().x(), p.y() - path.back().y()) > 1e-3f)
        path.push_back(p);
    if (path.empty())
      return;
    if (path.size() == 1) {
      std::vector<PhVector2f> dot;
      addRound(dot, path[0], half, 0.0f, 2.0f * kPi);
      fan(dot);
      return;
    }
    const auto direction = [&](size_t i) {
      const float dx = path[i + 1].x() - path[i].x();
      const float dy = path[i + 1].y() - path[i].y();
      const float length = std::hypot(dx, dy);
      return PhVector2f{dx / length, dy / length};
    };
    uint32_t left = 0, right = 0;
    for (size_t i = 0; i < path.size(); ++i) {
      const PhVector2f before = direction(i == 0 ? 0 : i - 1);
      const PhVector2f after = direction(i + 1 < path.size() ? i : i - 1);
      PhVector2f normal{-(before.y() + after.y()), before.x() + after.x()};
      const float length = std::hypot(normal.x(), normal.y());
      float reach = half;
      if (length > 1e-3f) {
        normal = {normal.x() / length, normal.y() / length};
        // Half the angle between the two: |sum| = 2 cos of it.
        reach = half / std::max(0.5f, length * 0.5f);
      } else {
        normal = {-before.y(), before.x()};
      }
      const uint32_t l = vertex(path[i].x() + normal.x() * reach,
                                path[i].y() + normal.y() * reach);
      const uint32_t r = vertex(path[i].x() - normal.x() * reach,
                                path[i].y() - normal.y() * reach);
      if (i > 0) {
        triangle(left, right, l);
        triangle(right, r, l);
      }
      left = l;
      right = r;
    }
    if (width < 2.0f)
      return;
    const auto cap = [&](const PhVector2f &at, const PhVector2f &away) {
      const float angle = std::atan2(away.y(), away.x());
      std::vector<PhVector2f> round;
      addRound(round, at, half, angle - kPi * 0.5f, angle + kPi * 0.5f);
      fan(round);
    };
    const PhVector2f first = direction(0);
    cap(path.front(), {-first.x(), -first.y()});
    cap(path.back(), direction(path.size() - 2));
  }
  void text(const PhFontFace &face, const PhPanelPainter::Item &item) {
    const PhTextLayout layout = phLayoutText(face, item.text);
    if (layout.glyphs.empty() || layout.width <= 0.0f)
      return;
    float size = item.width;
    if (layout.width * size > item.rect.width())
      size = item.rect.width() / layout.width;
    const float over = item.rect.width() - layout.width * size;
    const float x =
        item.rect.x() + (item.align == PhTextAlign::Left     ? 0.0f
                         : item.align == PhTextAlign::Center ? over * 0.5f
                                                             : over);
    const PhFontMetrics &metrics = face.metrics();
    const float baseline = item.rect.y() + item.rect.height() * 0.5f +
                           (metrics.ascent + metrics.descent) * 0.5f * size;
    for (const PhPositionedGlyph &glyph : layout.glyphs) {
      const PhGlyphMesh &mesh = face.glyphMesh(glyph.codepoint);
      const auto base = static_cast<uint32_t>(_vertices.size() / 2);
      for (const PhVector2f &v : mesh.vertices)
        vertex(x + (glyph.x + v.x()) * size,
               baseline - (glyph.y + v.y()) * size);
      for (const uint32_t index : mesh.indices)
        _indices.push_back(base + index);
    }
  }
};

double rounded(float value) {
  return std::round(static_cast<double>(value) * 100.0) / 100.0;
}

} // namespace

struct PhPanelPainter::Impl {
  std::vector<Item> items;
  std::optional<PhRectf> clip;
  std::shared_ptr<const PhFontFace> face;
  std::vector<Batch> batches;
  bool stale = false;
  std::vector<std::unique_ptr<PhShapeRenderer2d>> renderers; // one a batch

  void add(Item item) {
    item.clip = clip;
    items.push_back(std::move(item));
    stale = true;
  }
};

PhPanelPainter::PhPanelPainter() : _impl(std::make_unique<Impl>()) {}
PhPanelPainter::~PhPanelPainter() = default;

void PhPanelPainter::clear() {
  _impl->items.clear();
  _impl->clip.reset();
  _impl->stale = true;
}

void PhPanelPainter::clipTo(const PhRectf &rect) { _impl->clip = rect; }
void PhPanelPainter::clipNoMore() { _impl->clip.reset(); }

void PhPanelPainter::rect(const PhRectf &rect, const PhColor &color,
                          float radius) {
  if (rect.width() <= 0.0f || rect.height() <= 0.0f || color.a <= 0.0f)
    return;
  Item item;
  item.color = color;
  item.rect = rect;
  item.radius = radius;
  _impl->add(std::move(item));
}

void PhPanelPainter::frame(const PhRectf &rect, float width,
                           const PhColor &color, float radius) {
  const float half = width * 0.5f;
  const float x0 = rect.x() + half, y0 = rect.y() + half;
  const float x1 = rect.x() + rect.width() - half;
  const float y1 = rect.y() + rect.height() - half;
  if (x1 <= x0 || y1 <= y0)
    return;
  radius = std::clamp(radius - half, 0.0f, std::min(x1 - x0, y1 - y0) * 0.5f);
  std::vector<PhVector2f> points;
  // From the middle of the top and back there: no corner is an end.
  points.push_back({(x0 + x1) * 0.5f, y0});
  if (radius < 0.5f) {
    points.insert(points.end(), {{x1, y0}, {x1, y1}, {x0, y1}, {x0, y0}});
  } else {
    addRound(points, {x1 - radius, y0 + radius}, radius, -kPi * 0.5f, 0.0f);
    addRound(points, {x1 - radius, y1 - radius}, radius, 0.0f, kPi * 0.5f);
    addRound(points, {x0 + radius, y1 - radius}, radius, kPi * 0.5f, kPi);
    addRound(points, {x0 + radius, y0 + radius}, radius, kPi, kPi * 1.5f);
  }
  points.push_back({(x0 + x1) * 0.5f, y0});
  line(std::move(points), width, color);
}

void PhPanelPainter::line(std::vector<PhVector2f> points, float width,
                          const PhColor &color) {
  if (points.empty() || width <= 0.0f || color.a <= 0.0f)
    return;
  Item item;
  item.kind = Item::Kind::Line;
  item.color = color;
  item.width = width;
  item.points = std::move(points);
  _impl->add(std::move(item));
}

void PhPanelPainter::area(std::vector<PhVector2f> points,
                          const PhColor &color) {
  if (points.size() < 3 || color.a <= 0.0f)
    return;
  Item item;
  item.kind = Item::Kind::Area;
  item.color = color;
  item.points = std::move(points);
  _impl->add(std::move(item));
}

void PhPanelPainter::disc(const PhVector2f &center, float radius,
                          const PhColor &color) {
  rect({center.x() - radius, center.y() - radius, radius * 2.0f, radius * 2.0f},
       color, radius);
}

void PhPanelPainter::arc(const PhVector2f &center, float radius, float from,
                         float to, float width, const PhColor &color) {
  if (radius <= 0.0f || from == to)
    return;
  std::vector<PhVector2f> points;
  addRound(points, center, radius, from * kPi / 180.0f, to * kPi / 180.0f);
  line(std::move(points), width, color);
}

void PhPanelPainter::text(const std::string &text, const PhRectf &rect,
                          float height, const PhColor &color,
                          PhTextAlign align) {
  if (text.empty() || rect.width() <= 0.0f || height <= 0.0f || color.a <= 0.0f)
    return;
  Item item;
  item.kind = Item::Kind::Text;
  item.color = color;
  item.rect = rect;
  item.width = height;
  item.text = text;
  item.align = align;
  _impl->add(std::move(item));
}

std::vector<float> PhPanelPainter::places(const std::string &text,
                                          float height) const {
  const std::vector<char32_t> points = phDecodeUtf8(text);
  std::vector<float> places(points.size() + 1, 0.0f);
  if (!_impl->face || points.empty())
    return places;
  const PhTextLayout layout = phLayoutText(*_impl->face, text);
  for (size_t i = 0; i < std::min(points.size(), layout.glyphs.size()); ++i)
    places[i] = layout.glyphs[i].x * height;
  places.back() = layout.width * height;
  return places;
}

const std::vector<PhPanelPainter::Item> &PhPanelPainter::items() const {
  return _impl->items;
}

std::string PhPanelPainter::json() const {
  // Short names: a meter sends this many times a second.
  auto list = nlohmann::json::array();
  for (const Item &item : _impl->items) {
    nlohmann::json one;
    const auto byte = [](float v) {
      return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    one["c"] = {byte(item.color.r), byte(item.color.g), byte(item.color.b),
                rounded(item.color.a)};
    if (item.kind == Item::Kind::Rect || item.kind == Item::Kind::Text)
      one["r"] = {rounded(item.rect.x()), rounded(item.rect.y()),
                  rounded(item.rect.width()), rounded(item.rect.height())};
    if (item.clip)
      one["q"] = {rounded(item.clip->x()), rounded(item.clip->y()),
                  rounded(item.clip->width()), rounded(item.clip->height())};
    if (!item.points.empty()) {
      auto points = nlohmann::json::array();
      for (const PhVector2f &p : item.points) {
        points.push_back(rounded(p.x()));
        points.push_back(rounded(p.y()));
      }
      one["p"] = std::move(points);
    }
    switch (item.kind) {
    case Item::Kind::Rect:
      one["k"] = "r";
      one["o"] = rounded(item.radius);
      break;
    case Item::Kind::Line:
      one["k"] = "l";
      one["w"] = rounded(item.width);
      break;
    case Item::Kind::Area:
      one["k"] = "a";
      break;
    case Item::Kind::Text:
      one["k"] = "t";
      one["w"] = rounded(item.width);
      one["t"] = item.text;
      one["a"] = item.align == PhTextAlign::Left     ? "l"
                 : item.align == PhTextAlign::Center ? "c"
                                                     : "r";
      break;
    }
    list.push_back(std::move(one));
  }
  // A text that is no UTF-8 is a mark, not an exception in the middle of a
  // show.
  return list.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

void PhPanelPainter::setFace(std::shared_ptr<const PhFontFace> face) {
  if (_impl->face == face)
    return;
  _impl->face = std::move(face);
  _impl->stale = true;
}
const std::shared_ptr<const PhFontFace> &PhPanelPainter::face() const {
  return _impl->face;
}

std::shared_ptr<const PhFontFace> PhPanelPainter::systemFace() {
  // Looked for once: listing what is installed takes a while.
  static const std::shared_ptr<const PhFontFace> found =
      []() -> std::shared_ptr<const PhFontFace> {
    const std::vector<std::string> installed = PhFontSystem::listFamilies();
    // One that also has Japanese, which a person may well type into a field;
    // then whatever there is. A family goes by the name its file has first,
    // which on a Mac is in Japanese for the Japanese ones.
    struct Family {
      const char *name;
      const char *style = "";
    };
    for (const bool japanese : {true, false})
      for (const Family &family :
           {Family{"ヒラギノ角ゴシック", "W3"}, Family{"Hiragino Sans", "W3"},
            Family{"Yu Gothic UI"}, Family{"Noto Sans CJK JP"},
            Family{"Noto Sans"}, Family{"Segoe UI"}, Family{"DejaVu Sans"},
            Family{"Arial"}, Family{"sans-serif"}}) {
        // One that is not installed is not to be stood in for by another; that
        // is for the last of them.
        const std::string_view name = family.name;
        if (name != "sans-serif" &&
            !std::ranges::binary_search(installed, name))
          continue;
        const std::string file =
            PhFontSystem::resolve(family.name, family.style);
        if (file.empty())
          continue;
        auto face = std::make_shared<PhFontFace>();
        if (face->open(file) && face->hasGlyph(U'A') && face->hasGlyph(U'0') &&
            (!japanese || (face->hasGlyph(U'あ') && face->hasGlyph(U'夜'))))
          return face;
      }
    return nullptr;
  }();
  return found;
}

const std::vector<PhPanelPainter::Batch> &PhPanelPainter::batches() {
  if (!_impl->stale)
    return _impl->batches;
  _impl->stale = false;
  _impl->batches.clear();
  // Never the same twice: a renderer goes by it and by where the shape is.
  static std::atomic<uint64_t> revision{0};
  const PhFontFace *face =
      _impl->face && _impl->face->isReady() ? _impl->face.get() : nullptr;
  for (const Item &item : _impl->items) {
    if (_impl->batches.empty() || _impl->batches.back().color != item.color) {
      Batch batch;
      batch.color = item.color;
      batch.shape.layout = PhVertexLayout2d::Pos;
      batch.shape.revision = ++revision;
      _impl->batches.push_back(std::move(batch));
    }
    Mesh mesh(_impl->batches.back().shape);
    const size_t before = mesh.triangles();
    switch (item.kind) {
    case Item::Kind::Rect:
      mesh.rounded(item.rect, item.radius);
      break;
    case Item::Kind::Line:
      mesh.line(item.points, item.width);
      break;
    case Item::Kind::Area:
      mesh.fan(item.points);
      break;
    case Item::Kind::Text:
      if (face)
        mesh.text(*face, item);
      break;
    }
    if (item.clip)
      mesh.cut(before, *item.clip);
  }
  std::erase_if(_impl->batches,
                [](const Batch &batch) { return batch.shape.empty(); });
  return _impl->batches;
}

void PhPanelPainter::draw(PhGpuCommandBuffer &cb, const PhMatrix4f &toClip,
                          float opacity, PhGpuTextureFormat colorFormat) {
  const std::vector<Batch> &all = batches();
  while (_impl->renderers.size() < all.size())
    _impl->renderers.push_back(std::make_unique<PhShapeRenderer2d>());
  for (size_t i = 0; i < all.size(); ++i) {
    PhTextMaterial2d material;
    material.color = all[i].color;
    PhShapeDraw2d draw;
    draw.shape = &all[i].shape;
    draw.material = &material;
    draw.mvp = toClip;
    draw.opacity = opacity;
    draw.colorFormat = colorFormat;
    _impl->renderers[i]->draw(cb, draw);
  }
}

void PhPanelPainter::release() { _impl->renderers.clear(); }
