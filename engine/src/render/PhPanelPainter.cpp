#include "render/PhPanelPainter.hpp"

#include "font/PhFontFace.hpp"
#include "font/PhFontSystem.hpp"
#include "render/PhPaintMesh.hpp"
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
    phAddRound(points, {x1 - radius, y0 + radius}, radius, -kPi * 0.5f, 0.0f);
    phAddRound(points, {x1 - radius, y1 - radius}, radius, 0.0f, kPi * 0.5f);
    phAddRound(points, {x0 + radius, y1 - radius}, radius, kPi * 0.5f, kPi);
    phAddRound(points, {x0 + radius, y0 + radius}, radius, kPi, kPi * 1.5f);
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
  phAddRound(points, center, radius, from * kPi / 180.0f, to * kPi / 180.0f);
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
    PhShape2d &shape = _impl->batches.back().shape;
    PhPaintMesh mesh(shape.vertices, shape.indices);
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
        mesh.text(*face, item.text, item.rect, item.width, item.align);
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
