#include "PhTextComponent2d.hpp"
#include "PhFontResource.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhShape2d.hpp"
#include "PhTextMaterial2d.hpp"
#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {

// A glyph rasterized to an RGBA8 tile plus its packed atlas placement.
struct PackedGlyph {
  std::shared_ptr<PhImage> tile; // RGBA8
  int w = 0, h = 0;
  int offsetX = 0, offsetY = 0;
  int atlasX = 0, atlasY = 0;
};

// Convert an R8 coverage glyph to an RGBA8 tile (white with coverage in alpha).
std::shared_ptr<PhImage> toRgbaTile(const PhImage &cov) {
  auto out = std::make_shared<PhImage>(cov.width(), cov.height(),
                                       PhImage::Format::RGBA8);
  const uint8_t *s = cov.data();
  uint8_t *d = out->data();
  const size_t n = static_cast<size_t>(cov.width()) * cov.height();
  for (size_t i = 0; i < n; ++i) {
    uint8_t *o = d + i * 4;
    o[0] = 255;
    o[1] = 255;
    o[2] = 255;
    o[3] = s[i];
  }
  return out;
}

} // namespace

struct PhTextComponent2d::Impl {
  std::string text;
  int fontSize = 32;
  PhFontRenderMode mode = PhFontRenderMode::Polygon;
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f;
  PhTextLayout layout;
  PhVector2f contentSize{0.0f, 0.0f};

  PhResourceRef<PhFontResource> font;
  std::shared_ptr<PhImageTextureResource> atlas;

  PhTextMaterial2d material; // holds color + polygon flag
  PhShape2d shape;           // glyph geometry normalized to the node [0,1] frame
  uint64_t revision = 0;

  bool layoutDirty = true;
  bool dirty = true;
};

PhTextComponent2d::PhTextComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhTextComponent2d::~PhTextComponent2d() = default;

void PhTextComponent2d::setNode(PhNode2d *node) {
  if (getNode() == node)
    return;
  PhComponent2d::setNode(node);
  if (!node)
    return;
  if (updateLayout())
    syncNodeSize();
}

void PhTextComponent2d::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("text");
}
const std::string &PhTextComponent2d::getText() const {
  return _impl->text;
}

void PhTextComponent2d::setFontSize(int pixelSize) {
  pixelSize = std::max(1, pixelSize);
  if (_impl->fontSize == pixelSize)
    return;
  _impl->fontSize = pixelSize;
  _impl->dirty = true;
  if (updateLayout()) {
    updateContentSize();
    syncNodeSize();
  }
  notifyPropertyChanged("fontSize");
}
int PhTextComponent2d::getFontSize() const { return _impl->fontSize; }

void PhTextComponent2d::setColor(const PhColor &color) {
  if (_impl->material.color == color)
    return;
  _impl->material.color = color;
  notifyPropertyChanged("color");
}
PhColor PhTextComponent2d::getColor() const {
  return _impl->material.color;
}

void PhTextComponent2d::setRenderMode(PhFontRenderMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  _impl->dirty = true;
  notifyPropertyChanged("renderMode");
}
PhFontRenderMode PhTextComponent2d::getRenderMode() const {
  return _impl->mode;
}

void PhTextComponent2d::setAlign(PhTextAlign align) {
  if (_impl->align == align)
    return;
  _impl->align = align;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("align");
}
PhTextAlign PhTextComponent2d::getAlign() const { return _impl->align; }

void PhTextComponent2d::setLineSpacing(float spacing) {
  spacing = std::max(0.01f, spacing);
  if (std::abs(_impl->lineSpacing - spacing) < 1e-6f)
    return;
  _impl->lineSpacing = spacing;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("lineSpacing");
}
float PhTextComponent2d::getLineSpacing() const {
  return _impl->lineSpacing;
}

PhVector2f PhTextComponent2d::getContentSize() const {
  return _impl->contentSize;
}

void PhTextComponent2d::setFont(PhSharedRef<PhFontResource> font) {
  if (_impl->font.shared() == font.shared())
    return;
  _impl->font.set(font.shared());
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("font");
}
PhSharedRef<PhFontResource> PhTextComponent2d::getFont() const {
  return _impl->font.shared();
}

bool PhTextComponent2d::updateLayout() {
  if (!_impl->layoutDirty)
    return true;
  if (!_impl->font)
    return false;
  _impl->font->load();
  if (!_impl->font->isFaceReady())
    return false;
  _impl->layout =
      phLayoutText(*_impl->font, _impl->text, _impl->align, _impl->lineSpacing);
  _impl->layoutDirty = false;
  updateContentSize();
  syncNodeSize();
  return true;
}

void PhTextComponent2d::updateContentSize() {
  const float fontSize = static_cast<float>(_impl->fontSize);
  _impl->contentSize = {
      std::max(0.0f, _impl->layout.width * fontSize),
      std::max(0.0f, _impl->layout.height * fontSize),
  };
}

void PhTextComponent2d::syncNodeSize() {
  auto *node = getNode();
  if (!node)
    return;
  node->setSize({std::max(1.0f, _impl->contentSize.x()),
                 std::max(1.0f, _impl->contentSize.y())});
}

void PhTextComponent2d::rebuild() {
  _impl->shape.vertices.clear();
  _impl->shape.indices.clear();
  _impl->dirty = false;
  _impl->material.polygon = (_impl->mode == PhFontRenderMode::Polygon);

  if (!updateLayout() || _impl->text.empty() || !_impl->font ||
      _impl->layout.glyphs.empty()) {
    _impl->shape.revision = ++_impl->revision;
    return;
  }

  const float cw = _impl->contentSize.x();
  const float ch = _impl->contentSize.y();
  if (cw <= 0.0f || ch <= 0.0f) {
    _impl->shape.revision = ++_impl->revision;
    return;
  }

  PhFontResource &font = *_impl->font;
  const PhTextLayout &layout = _impl->layout;
  const float fs = static_cast<float>(_impl->fontSize);
  const float ascent = font.metrics().ascent * fs;
  // Normalize pixel-space glyph coords to the node [0,1] frame so the generic
  // renderer's getRenderMatrix (node.size == contentSize) reproduces the exact
  // pixel placement (pivot cancels). This is what enables warp / mask on text.
  auto nX = [&](float px) { return px / cw; };
  auto nY = [&](float py) { return py / ch + 1.0f - ascent / ch; };

  // Polygon mode: solid triangle geometry from each glyph's triangulated mesh.
  if (_impl->mode == PhFontRenderMode::Polygon) {
    _impl->shape.layout = PhVertexLayout2d::Pos;
    auto &verts = _impl->shape.vertices;
    auto &indices = _impl->shape.indices;
    for (const PhPositionedGlyph &pg : layout.glyphs) {
      const PhGlyphMesh &mesh = font.glyphMesh(pg.codepoint);
      if (mesh.vertices.empty())
        continue;
      uint32_t base = static_cast<uint32_t>(verts.size() / 2);
      for (const PhVector2f &v : mesh.vertices) {
        verts.push_back(nX((pg.x + v.x()) * fs));
        verts.push_back(nY((pg.y + v.y()) * fs));
      }
      for (uint32_t idx : mesh.indices)
        indices.push_back(base + idx);
    }
    _impl->shape.revision = ++_impl->revision;
    return;
  }

  // Atlas mode (raster / SDF / MSDF): rasterize each unique glyph into a tile.
  std::unordered_map<char32_t, PackedGlyph> glyphs;
  for (const PhPositionedGlyph &pg : layout.glyphs) {
    if (glyphs.count(pg.codepoint))
      continue;
    PhGlyphBitmap bmp = font.glyphBitmap(pg.codepoint, _impl->fontSize);
    if (!bmp.image)
      continue; // whitespace / empty
    PackedGlyph g;
    g.tile = toRgbaTile(*bmp.image);
    g.w = bmp.image->width();
    g.h = bmp.image->height();
    g.offsetX = bmp.offsetX;
    g.offsetY = bmp.offsetY;
    glyphs.emplace(pg.codepoint, std::move(g));
  }
  if (glyphs.empty()) {
    _impl->shape.revision = ++_impl->revision;
    return;
  }

  // Shelf-pack tiles into a single atlas.
  constexpr int pad = 1;
  int atlasW = 128;
  for (auto &[cp, g] : glyphs)
    atlasW = std::max(atlasW, g.w + 2 * pad);
  int penX = pad, penY = pad, rowH = 0;
  for (auto &[cp, g] : glyphs) {
    if (penX + g.w + pad > atlasW) {
      penX = pad;
      penY += rowH + pad;
      rowH = 0;
    }
    g.atlasX = penX;
    g.atlasY = penY;
    penX += g.w + pad;
    rowH = std::max(rowH, g.h);
  }
  int atlasH = penY + rowH + pad;

  PhImage atlasImage(atlasW, atlasH, PhImage::Format::RGBA8);
  atlasImage.fill(0, 0, 0, 0);
  uint8_t *dst = atlasImage.data();
  for (auto &[cp, g] : glyphs) {
    const uint8_t *src = g.tile->data();
    for (int y = 0; y < g.h; ++y)
      std::memcpy(
          dst + ((static_cast<size_t>(g.atlasY + y) * atlasW) + g.atlasX) * 4,
          src + static_cast<size_t>(y) * g.w * 4, static_cast<size_t>(g.w) * 4);
  }

  if (!_impl->atlas)
    _impl->atlas = std::make_shared<PhImageTextureResource>();
  _impl->atlas->setImage(std::make_shared<PhImage>(std::move(atlasImage)));
  _impl->atlas->prepareGpuResources();

  // Build normalized glyph quads (Y-up local pixels, baseline at y = 0).
  _impl->shape.layout = PhVertexLayout2d::PosUV;
  auto &verts = _impl->shape.vertices;
  auto &indices = _impl->shape.indices;
  const float fAtlasW = static_cast<float>(atlasW);
  const float fAtlasH = static_cast<float>(atlasH);
  for (const PhPositionedGlyph &pg : layout.glyphs) {
    auto it = glyphs.find(pg.codepoint);
    if (it == glyphs.end())
      continue;
    const PackedGlyph &g = it->second;

    const float left = pg.x * fs + g.offsetX;
    const float top = pg.y * fs + g.offsetY;
    const float right = left + g.w;
    const float bottom = top - g.h;

    const float u0 = g.atlasX / fAtlasW;
    const float u1 = (g.atlasX + g.w) / fAtlasW;
    const float v0 = g.atlasY / fAtlasH;
    const float v1 = (g.atlasY + g.h) / fAtlasH;

    uint32_t base = static_cast<uint32_t>(verts.size() / 4);
    verts.insert(verts.end(), {nX(left), nY(top), u0, v0});
    verts.insert(verts.end(), {nX(right), nY(top), u1, v0});
    verts.insert(verts.end(), {nX(right), nY(bottom), u1, v1});
    verts.insert(verts.end(), {nX(left), nY(bottom), u0, v1});
    indices.insert(indices.end(),
                   {base + 0, base + 1, base + 2, base + 0, base + 2, base + 3});
  }
  _impl->shape.revision = ++_impl->revision;
}

const PhShape2d *PhTextComponent2d::shape() const {
  return &_impl->shape;
}
PhTextureResource *PhTextComponent2d::texture() const {
  return _impl->mode == PhFontRenderMode::Polygon ? nullptr
                                                  : _impl->atlas.get();
}
PhMaterial2d *PhTextComponent2d::material() const {
  return &_impl->material;
}

void PhTextComponent2d::updateTextures() {
  if (_impl->layoutDirty)
    updateLayout();
  if (_impl->dirty)
    rebuild();
}

void PhTextComponent2d::onLoad() {
  _impl->font.setActive(true);
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
}

void PhTextComponent2d::onUnload() { _impl->font.setActive(false); }

PH_REGISTRATION {
  PhType<PhTextComponent2d>("PhTextComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Text")
      .type_meta("presetCategory", "2D")
      .type_meta("presetCompanions", "PhRendererComponent2d")
      .begin_enum<PhFontRenderMode>("FontRenderMode")
      .value("Raster", PhFontRenderMode::Raster)
      .value("Polygon", PhFontRenderMode::Polygon)
      .end_enum()
      .begin_enum<PhTextAlign>("TextAlign")
      .value("Left", PhTextAlign::Left)
      .value("Center", PhTextAlign::Center)
      .value("Right", PhTextAlign::Right)
      .end_enum()
      .property("text", &PhTextComponent2d::getText,
                &PhTextComponent2d::setText)
      // Stored as a resource reference (id), resolved on load.
      .property("font", &PhTextComponent2d::getFont,
                &PhTextComponent2d::setFont)
      .property("fontSize", &PhTextComponent2d::getFontSize,
                &PhTextComponent2d::setFontSize)
      .property(
          "color",
          [](const PhTextComponent2d &t) { return t.getColor(); },
          [](PhTextComponent2d &t, const PhColor &v) { t.setColor(v); })
      .property("renderMode", &PhTextComponent2d::getRenderMode,
                &PhTextComponent2d::setRenderMode)
      .property("align", &PhTextComponent2d::getAlign,
                &PhTextComponent2d::setAlign)
      .property("lineSpacing", &PhTextComponent2d::getLineSpacing,
                &PhTextComponent2d::setLineSpacing)
      .readonly_property("contentSize",
                         &PhTextComponent2d::getContentSize)
      .property_meta("editorVisible", false)
      .property_meta("transient", true);
}
