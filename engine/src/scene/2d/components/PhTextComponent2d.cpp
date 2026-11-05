#include "PhTextComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhFontResource.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhShape2d.hpp"
#include "PhTextMaterial2d.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

struct PhTextComponent2d::Impl {
  std::string text;
  int fontSize = 32;
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f;
  PhTextLayout layout;
  PhVector2f contentSize{0.0f, 0.0f};

  PhResourceClaim<PhFontResource> font;
  PhTextMaterial2d material; // holds the fill colour
  PhShape2d shape; // glyph triangles normalized to the node [0,1] frame
  uint64_t revision = 0;

  PhObject::PropertyChangeConnectionId nodeSizeConnection = 0;
  bool syncingNodeSize = false;
  bool layoutDirty = true;
  bool dirty = true;
};

PhTextComponent2d::PhTextComponent2d() : _impl(std::make_unique<Impl>()) {}
PhTextComponent2d::~PhTextComponent2d() = default;

void PhTextComponent2d::setNode(PhNode2d *node) {
  if (getNode() == node)
    return;
  if (auto *oldNode = getNode(); oldNode && _impl->nodeSizeConnection != 0)
    oldNode->disconnectPropertyChanged(_impl->nodeSizeConnection);
  _impl->nodeSizeConnection = 0;

  PhComponent2d::setNode(node);
  if (!node)
    return;

  // An external resize (gizmo) refits fontSize so the text scales to the box.
  _impl->nodeSizeConnection =
      node->onPropertyChanged([this](const PhPropertyChangeEvent &event) {
        if (event.propertyPath != "size" || _impl->syncingNodeSize)
          return;
        syncFontSizeToNode();
      });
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
const std::string &PhTextComponent2d::getText() const { return _impl->text; }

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
PhColor PhTextComponent2d::getColor() const { return _impl->material.color; }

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
float PhTextComponent2d::getLineSpacing() const { return _impl->lineSpacing; }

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
  _impl->layout = phLayoutText(_impl->font->face(), _impl->text, _impl->align,
                               _impl->lineSpacing);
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
  _impl->syncingNodeSize = true;
  node->setSize({std::max(1.0f, _impl->contentSize.x()),
                 std::max(1.0f, _impl->contentSize.y())});
  _impl->syncingNodeSize = false;
}

void PhTextComponent2d::syncFontSizeToNode() {
  auto *node = getNode();
  if (!node || _impl->layout.glyphs.empty())
    return;

  // Largest fontSize whose content fits the node box, aspect-locked.
  float fitted = std::numeric_limits<float>::max();
  if (_impl->layout.width > 1e-6f)
    fitted = std::min(fitted, node->size().x() / _impl->layout.width);
  if (_impl->layout.height > 1e-6f)
    fitted = std::min(fitted, node->size().y() / _impl->layout.height);
  if (!std::isfinite(fitted))
    return;

  const int fontSize =
      std::max(1, static_cast<int>(std::floor(fitted + 1e-4f)));
  if (_impl->fontSize != fontSize) {
    _impl->fontSize = fontSize;
    _impl->dirty = true;
    updateContentSize();
    notifyPropertyChanged("fontSize");
  }
  // Snap the box back to the aspect-locked content size (required so
  // node.size == contentSize keeps the normalized geometry correct).
  syncNodeSize();
}

void PhTextComponent2d::rebuild() {
  _impl->shape.vertices.clear();
  _impl->shape.indices.clear();
  _impl->shape.layout = PhVertexLayout2d::Pos;
  _impl->dirty = false;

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

  const PhFontFace &font = _impl->font->face();
  const PhTextLayout &layout = _impl->layout;
  const float fs = static_cast<float>(_impl->fontSize);
  const float ascent = font.metrics().ascent * fs;
  // Normalize pixel-space glyph coords to the node [0,1] frame so the generic
  // renderer's getRenderMatrix (node.size == contentSize) reproduces the exact
  // pixel placement (pivot cancels; fontSize cancels — geometry is scale-free).
  auto nX = [&](float px) { return px / cw; };
  auto nY = [&](float py) { return py / ch + 1.0f - ascent / ch; };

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
}

const PhShape2d *PhTextComponent2d::shape() const { return &_impl->shape; }
PhMaterial2d *PhTextComponent2d::material() const { return &_impl->material; }

void PhTextComponent2d::onUpdateContent() {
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
  PhType<PhTextComponent2d>("TextComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Text")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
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
          "color", [](const PhTextComponent2d &t) { return t.getColor(); },
          [](PhTextComponent2d &t, const PhColor &v) { t.setColor(v); })
      .property("align", &PhTextComponent2d::getAlign,
                &PhTextComponent2d::setAlign)
      .property("lineSpacing", &PhTextComponent2d::getLineSpacing,
                &PhTextComponent2d::setLineSpacing)
      .readonly_property("contentSize", &PhTextComponent2d::getContentSize)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}
