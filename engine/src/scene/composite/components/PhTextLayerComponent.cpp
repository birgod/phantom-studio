#include "scene/composite/components/PhTextLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhTextMaterial2d.hpp"
#include "resource/font/PhFontResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhTextAnimatorLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

struct PhTextLayerComponent::Impl {
  PhLayer *connectedLayer = nullptr; // whose size changes are listened to
  std::string text;
  int fontSize = 32;
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f;
  float letterSpacing = 0.0f;
  PhTextLayout layout;
  PhVector2f contentSize{0.0f, 0.0f};
  float capHeight = 0.0f; // of the font, for a size of 1

  PhRef<PhFontResource> font;
  // The face the layout and the glyphs are from: held, so a face chosen
  // meanwhile cannot close it under them, and compared, so the text is laid
  // out again in the new one.
  std::shared_ptr<const PhFontFace> laidOutWith;
  PhTextMaterial2d material; // holds the fill colour
  // Where letters have colours of their own, which are then in the shape.
  PhDrawingMaterial2d letterMaterial;
  PhShape2d shape; // glyph triangles normalized to the node [0,1] frame
  uint64_t revision = 0;

  std::vector<const PhTextAnimatorLayerComponent *> animators;
  std::vector<uint64_t> animated; // their revisions the shape is of

  PhSignal<PhPropertyChangeEvent>::ConnectionId nodeSizeConnection = 0;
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
    oldNode->propertyChanged().disconnect(_impl->nodeSizeConnection);
  _impl->nodeSizeConnection = 0;
  _impl->connectedLayer = layer();
  auto *node = _impl->connectedLayer;
  if (!node)
    return;

  // An external resize (gizmo) refits fontSize so the text scales to the box.
  _impl->nodeSizeConnection = node->propertyChanged().connect(
      [this](const PhPropertyChangeEvent &event) {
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
const std::string &PhTextLayerComponent::text() const { return _impl->text; }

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
int PhTextLayerComponent::fontSize() const { return _impl->fontSize; }

void PhTextLayerComponent::setColor(const PhColor &color) {
  if (_impl->material.color == color)
    return;
  _impl->material.color = color;
  // Letters with colours of their own have it in the shape.
  if (!_impl->animators.empty())
    _impl->dirty = true;
  notifyPropertyChanged("color");
}
PhColor PhTextLayerComponent::color() const { return _impl->material.color; }

void PhTextLayerComponent::setAlign(PhTextAlign align) {
  if (_impl->align == align)
    return;
  _impl->align = align;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("align");
}
PhTextAlign PhTextLayerComponent::align() const { return _impl->align; }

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
float PhTextLayerComponent::lineSpacing() const { return _impl->lineSpacing; }

void PhTextLayerComponent::setLetterSpacing(float spacing) {
  if (!std::isfinite(spacing) ||
      std::abs(_impl->letterSpacing - spacing) < 1e-6f)
    return;
  _impl->letterSpacing = spacing;
  _impl->layoutDirty = true;
  _impl->dirty = true;
  updateLayout();
  notifyPropertyChanged("letterSpacing");
}
float PhTextLayerComponent::letterSpacing() const {
  return _impl->letterSpacing;
}

PhVector2f PhTextLayerComponent::contentSize() const {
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
PhRef<PhFontResource> PhTextLayerComponent::font() const {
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
  _impl->layout = phLayoutText(*face, _impl->text, _impl->align,
                               _impl->lineSpacing, _impl->letterSpacing);
  const float capital = face->glyphMetrics(U'H').bearingY;
  _impl->capHeight = capital > 0.0f ? capital : face->metrics().ascent;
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
  auto *node = layer();
  if (!node)
    return;
  _impl->syncingLayerSize = true;
  node->setSize({std::max(1.0f, _impl->contentSize.x()),
                 std::max(1.0f, _impl->contentSize.y())});
  _impl->syncingLayerSize = false;
}

void PhTextLayerComponent::syncFontSizeToLayer() {
  auto *node = layer();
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
  // `places` takes a glyph's outline to pixels.
  auto &verts = _impl->shape.vertices;
  auto &indices = _impl->shape.indices;
  bool coloured = false;
  const auto put = [&](char32_t glyph, const PhVectorTransform &places,
                       const PhColor &own) {
    const PhGlyphMesh &mesh = font.glyphMesh(glyph);
    if (mesh.vertices.empty())
      return;
    const float m[6] = {places[0] / cw, places[1] / ch,
                        places[2] / cw, places[3] / ch,
                        places[4] / cw, places[5] / ch + 1.0f - ascent / ch};
    const size_t from = verts.size();
    const size_t stride = _impl->shape.floatsPerVertex();
    const uint32_t base = static_cast<uint32_t>(from / stride);
    verts.resize(from + mesh.vertices.size() * stride);
    float *to = verts.data() + from;
    for (const PhVector2f &v : mesh.vertices) {
      const float x = v.x(), y = v.y();
      *to++ = m[0] * x + m[2] * y + m[4];
      *to++ = m[1] * x + m[3] * y + m[5];
      if (coloured) {
        *to++ = own.r;
        *to++ = own.g;
        *to++ = own.b;
        *to++ = own.a;
      }
    }
    const size_t first = indices.size();
    indices.resize(first + mesh.indices.size());
    for (size_t i = 0; i < mesh.indices.size(); ++i)
      indices[first + i] = base + mesh.indices[i];
  };

  if (_impl->animators.empty()) {
    for (const PhPositionedGlyph &pg : layout.glyphs)
      put(pg.codepoint, {fs, 0.0f, 0.0f, fs, pg.x * fs, pg.y * fs}, color());
  } else {
    const auto letters = PhTextAnimatorLayerComponent::arranged(
        {layout, _impl->align, fs, _impl->capHeight, color()},
        _impl->animators);
    coloured = std::ranges::any_of(
        letters, [&](const auto &letter) { return letter.color != color(); });
    if (coloured)
      _impl->shape.layout = PhVertexLayout2d::PosPaint;
    for (size_t i = 0; i < letters.size(); ++i) {
      const auto &[places, own] = letters[i];
      const bool seen = !coloured || own.a > 0.0f;
      if (seen &&
          std::ranges::all_of(places, [](float m) { return std::isfinite(m); }))
        put(layout.glyphs[i].codepoint, places, own);
    }
  }
  _impl->shape.revision = ++_impl->revision;
}

const PhShape2d *PhTextLayerComponent::shape() const { return &_impl->shape; }
PhMaterial2d *PhTextLayerComponent::material() const {
  if (_impl->shape.layout == PhVertexLayout2d::PosPaint)
    return &_impl->letterMaterial;
  return &_impl->material;
}

void PhTextLayerComponent::onUpdateContent() {
  _impl->animators.clear();
  if (const PhLayer *on = layer())
    for (auto *component : on->allComponents())
      if (auto *animator =
              dynamic_cast<PhTextAnimatorLayerComponent *>(component);
          animator && animator->isEnabled()) {
        animator->lookAround();
        _impl->animators.push_back(animator);
      }
  if (!std::ranges::equal(_impl->animators, _impl->animated, {},
                          &PhTextAnimatorLayerComponent::revision)) {
    _impl->animated.clear();
    for (const auto *animator : _impl->animators)
      _impl->animated.push_back(animator->revision());
    _impl->dirty = true;
  }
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
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Text")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .beginEnum<PhTextAlign>("TextAlign")
      .value("Left", PhTextAlign::Left)
      .value("Center", PhTextAlign::Center)
      .value("Right", PhTextAlign::Right)
      .endEnum()
      .property("text", &PhTextLayerComponent::text,
                &PhTextLayerComponent::setText)
      // Stored as a resource reference (id), resolved on load.
      .property("font", &PhTextLayerComponent::font,
                &PhTextLayerComponent::setFont)
      .property("fontSize", &PhTextLayerComponent::fontSize,
                &PhTextLayerComponent::setFontSize)
      .property("color", &PhTextLayerComponent::color,
                &PhTextLayerComponent::setColor)
      .property("align", &PhTextLayerComponent::align,
                &PhTextLayerComponent::setAlign)
      .property("lineSpacing", &PhTextLayerComponent::lineSpacing,
                &PhTextLayerComponent::setLineSpacing)
      .property("letterSpacing", &PhTextLayerComponent::letterSpacing,
                &PhTextLayerComponent::setLetterSpacing)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Added between a letter and the next, as a part of the font size: "
            "0.1 is a tenth of it.")
      .readOnlyProperty("contentSize", &PhTextLayerComponent::contentSize)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient);
}
