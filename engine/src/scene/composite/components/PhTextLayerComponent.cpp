#include "scene/composite/components/PhTextLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhTextMaterial2d.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

struct PhTextLayerComponent::Impl {
  PhLayer *connectedLayer = nullptr; // whose size changes are listened to
  std::string text;
  int fontSize = 32;
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f;
  PhTextLayout layout;
  PhVector2f contentSize{0.0f, 0.0f};

  PhRef<PhFontResource> font;
  // The face the layout and the glyphs are from: held, so a face chosen
  // meanwhile cannot close it under them, and compared, so the text is laid
  // out again in the new one.
  std::shared_ptr<const PhFontFace> laidOutWith;
  PhTextMaterial2d material; // holds the fill colour
  PhShape2d shape; // glyph triangles normalized to the node [0,1] frame
  uint64_t revision = 0;

  PhObject::PropertyChangeConnectionId nodeSizeConnection = 0;
  bool syncingLayerSize = false;
  bool layoutDirty = true;
  bool dirty = true;
};

PhTextLayerComponent::PhTextLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhTextLayerComponent::~PhTextLayerComponent() = default;

void PhTextLayerComponent::onOwnerChanged() {
  if (auto *oldNode = _impl->connectedLayer;
      oldNode && _impl->nodeSizeConnection != 0)
    oldNode->disconnectPropertyChanged(_impl->nodeSizeConnection);
  _impl->nodeSizeConnection = 0;
  _impl->connectedLayer = getLayer();
  auto *node = _impl->connectedLayer;
  if (!node)
    return;

  // An external resize (gizmo) refits fontSize so the text scales to the box.
  _impl->nodeSizeConnection =
      node->onPropertyChanged([this](const PhPropertyChangeEvent &event) {
        if (event.propertyPath != "size" || _impl->syncingLayerSize)
          return;
        syncFontSizeToLayer();
      });
  if (updateLayout())
    syncLayerSize();
}

void PhTextLayerComponent::setText(const std::string &text) {
  if (_impl->text == text)
    return;
  _impl->text = text;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("text");
}
const std::string &PhTextLayerComponent::getText() const { return _impl->text; }

void PhTextLayerComponent::setFontSize(int pixelSize) {
  pixelSize = std::max(1, pixelSize);
  if (_impl->fontSize == pixelSize)
    return;
  _impl->fontSize = pixelSize;
  _impl->dirty = true;
  if (updateLayout()) {
    updateContentSize();
    syncLayerSize();
  }
  notifyPropertyChanged("fontSize");
}
int PhTextLayerComponent::getFontSize() const { return _impl->fontSize; }

void PhTextLayerComponent::setColor(const PhColor &color) {
  if (_impl->material.color == color)
    return;
  _impl->material.color = color;
  notifyPropertyChanged("color");
}
PhColor PhTextLayerComponent::getColor() const { return _impl->material.color; }

void PhTextLayerComponent::setAlign(PhTextAlign align) {
  if (_impl->align == align)
    return;
  _impl->align = align;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("align");
}
PhTextAlign PhTextLayerComponent::getAlign() const { return _impl->align; }

void PhTextLayerComponent::setLineSpacing(float spacing) {
  spacing = std::max(0.01f, spacing);
  if (std::abs(_impl->lineSpacing - spacing) < 1e-6f)
    return;
  _impl->lineSpacing = spacing;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("lineSpacing");
}
float PhTextLayerComponent::getLineSpacing() const {
  return _impl->lineSpacing;
}

PhVector2f PhTextLayerComponent::getContentSize() const {
  return _impl->contentSize;
}

void PhTextLayerComponent::setFont(PhRef<PhFontResource> font) {
  if (_impl->font.shared() == font.shared())
    return;
  _impl->font = font.shared();
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("font");
}
PhRef<PhFontResource> PhTextLayerComponent::getFont() const {
  return _impl->font.shared();
}

bool PhTextLayerComponent::updateLayout() {
  if (!_impl->layoutDirty)
    return true;
  if (!_impl->font)
    return false;
  _impl->font->load();
  std::shared_ptr<const PhFontFace> face = _impl->font->face();
  if (!face->isReady())
    return false;
  _impl->layout =
      phLayoutText(*face, _impl->text, _impl->align, _impl->lineSpacing);
  _impl->laidOutWith = std::move(face);
  _impl->layoutDirty = false;
  updateContentSize();
  syncLayerSize();
  return true;
}

void PhTextLayerComponent::updateContentSize() {
  const float fontSize = static_cast<float>(_impl->fontSize);
  _impl->contentSize = {
      std::max(0.0f, _impl->layout.width * fontSize),
      std::max(0.0f, _impl->layout.height * fontSize),
  };
}

void PhTextLayerComponent::syncLayerSize() {
  auto *node = getLayer();
  if (!node)
    return;
  _impl->syncingLayerSize = true;
  node->setSize({std::max(1.0f, _impl->contentSize.x()),
                 std::max(1.0f, _impl->contentSize.y())});
  _impl->syncingLayerSize = false;
}

void PhTextLayerComponent::syncFontSizeToLayer() {
  auto *node = getLayer();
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
  syncLayerSize();
}

void PhTextLayerComponent::rebuild() {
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

  const PhFontFace &font = *_impl->laidOutWith;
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

const PhShape2d *PhTextLayerComponent::shape() const { return &_impl->shape; }
PhMaterial2d *PhTextLayerComponent::material() const {
  return &_impl->material;
}

void PhTextLayerComponent::onUpdateContent() {
  if (_impl->font && _impl->laidOutWith &&
      _impl->font->face() != _impl->laidOutWith) {
    _impl->layoutDirty = true;
    _impl->dirty = true;
  }
  if (_impl->layoutDirty)
    updateLayout();
  if (_impl->dirty)
    rebuild();
}

void PhTextLayerComponent::onLoad() {
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
}

PH_REGISTRATION {
  PhType<PhTextLayerComponent>("TextLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Text")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .begin_enum<PhTextAlign>("TextAlign")
      .value("Left", PhTextAlign::Left)
      .value("Center", PhTextAlign::Center)
      .value("Right", PhTextAlign::Right)
      .end_enum()
      .property("text", &PhTextLayerComponent::getText,
                &PhTextLayerComponent::setText)
      // Stored as a resource reference (id), resolved on load.
      .property("font", &PhTextLayerComponent::getFont,
                &PhTextLayerComponent::setFont)
      .property("fontSize", &PhTextLayerComponent::getFontSize,
                &PhTextLayerComponent::setFontSize)
      .property(
          "color", [](const PhTextLayerComponent &t) { return t.getColor(); },
          [](PhTextLayerComponent &t, const PhColor &v) { t.setColor(v); })
      .property("align", &PhTextLayerComponent::getAlign,
                &PhTextLayerComponent::setAlign)
      .property("lineSpacing", &PhTextLayerComponent::getLineSpacing,
                &PhTextLayerComponent::setLineSpacing)
      .readonly_property("contentSize", &PhTextLayerComponent::getContentSize)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}
