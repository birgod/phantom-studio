#include "scene/composite/components/PhSvgLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPictureShape2d.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "render/PhVectorDocument2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "resource/vector/PhSvgResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerVectorPicture.hpp"

#include <optional>

namespace {

// What was drawn into a texture; white where it is to be of one colour.
class DrawnMaterial : public PhSpriteMaterial2d {
public:
  std::optional<PhColor> oneColor;
  PhTextureResource *texture = nullptr;

  PhTextureResource *textureResource() const override { return texture; }
  PhByteArray fragmentUniform(float opacity, bool hasTexture,
                              const PhColor &tint) const override {
    const PhColor one = oneColor.value_or(PhColor{1.0f, 1.0f, 1.0f, 1.0f});
    return PhSpriteMaterial2d::fragmentUniform(
        opacity, hasTexture,
        {tint.r * one.r, tint.g * one.g, tint.b * one.b, tint.a * one.a});
  }
};

} // namespace

struct PhSvgLayerComponent::Impl {
  PhRef<PhSvgResource> picture;
  bool singleColor = false;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};

  // What `shape` was made of, held so that another is told from it.
  std::shared_ptr<const PhSvgResource::Drawing> drawing;
  PhShape2d shape; // all of the layer where it is drawn into a texture
  uint64_t revision = 0;
  PhImageTextureResource colors{PhTextureWrap::ClampToEdge};
  PhPictureMaterial2d material;

  // What shapes alone do not show.
  bool isDrawnFirst = false;
  PhLayerVectorPicture drawnPicture;
  DrawnMaterial drawnMaterial;
  struct Drawn {
    PhLayerVectorPicture::Pixels pixels;
    bool isWhite = false;
    bool operator==(const Drawn &) const = default;
  };
  std::optional<Drawn> drawn; // what the texture shows

  void recolor() {
    material.oneColor = singleColor ? std::optional(color) : std::nullopt;
    drawnMaterial.oneColor = material.oneColor;
  }
};

PhSvgLayerComponent::PhSvgLayerComponent() : _impl(std::make_unique<Impl>()) {
  _impl->material.setColorsTexture(&_impl->colors);
  _impl->drawnMaterial.texture = _impl->drawnPicture.resource();
}
PhSvgLayerComponent::~PhSvgLayerComponent() = default;

PhRef<PhSvgResource> PhSvgLayerComponent::picture() const {
  return _impl->picture;
}
void PhSvgLayerComponent::setPicture(PhRef<PhSvgResource> picture) {
  if (_impl->picture.get() == picture.get())
    return;
  _impl->picture = std::move(picture);
  notifyPropertyChanged("picture");
}

bool PhSvgLayerComponent::singleColor() const { return _impl->singleColor; }
void PhSvgLayerComponent::setSingleColor(bool single) {
  if (_impl->singleColor == single)
    return;
  _impl->singleColor = single;
  _impl->recolor();
  notifyPropertyChanged("singleColor");
}
PhColor PhSvgLayerComponent::color() const { return _impl->color; }
void PhSvgLayerComponent::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  _impl->recolor();
  notifyPropertyChanged("color");
}

PhVector2f PhSvgLayerComponent::preferredLayerSize() const {
  return _impl->picture ? _impl->picture->size() : PhVector2f{0.0f, 0.0f};
}

const PhShape2d *PhSvgLayerComponent::shape() const {
  // Without its texture it would be a plain rectangle.
  if (_impl->isDrawnFirst && !_impl->drawn)
    return nullptr;
  return &_impl->shape;
}
PhMaterial2d *PhSvgLayerComponent::material() const {
  if (_impl->isDrawnFirst)
    return &_impl->drawnMaterial;
  return &_impl->material;
}

void PhSvgLayerComponent::onUpdateContent() {
  auto drawing = _impl->picture ? _impl->picture->drawing() : nullptr;
  if (drawing == _impl->drawing)
    return;
  // One being read again keeps what there was until it is there.
  if (!drawing && _impl->picture &&
      _impl->picture->loadStatus() == PhResourceStatus::Loading)
    return;
  _impl->drawing = std::move(drawing);
  _impl->isDrawnFirst = _impl->drawing &&
                        _impl->drawing->picture.size.x() > 0 &&
                        _impl->drawing->picture.size.y() > 0 &&
                        !_impl->drawing->document->isAllInPicture();
  _impl->drawn.reset();
  if (!_impl->isDrawnFirst)
    _impl->drawnPicture.release();
  PhPictureShape2d made;
  if (_impl->isDrawnFirst) {
    made.shape = PhShape2d::rect();
  } else if (_impl->drawing) {
    made = PhPictureShape2d::make(_impl->drawing->picture,
                                  _impl->drawing->surface);
    if (made.colors) {
      _impl->colors.setImage(std::move(made.colors));
      _impl->colors.prepareGpuResources();
    }
  }
  // As long as nobody has chosen another.
  if (auto *node = layer(); node && _impl->drawing)
    node->setSizeIfUnauthored(_impl->drawing->picture.size);
  _impl->shape = std::move(made.shape);
  _impl->shape.revision = ++_impl->revision;
}

// Here rather than with the content: whatever scales the layer has done so by
// now, and one nobody draws costs nothing.
void PhSvgLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  if (!layer() || !_impl->isDrawnFirst)
    return;
  const Impl::Drawn now{PhLayerVectorPicture::pixelsOf(*layer()),
                        _impl->singleColor};
  if (now.pixels.empty() || _impl->drawn == now)
    return;
  _impl->drawn.reset();
  const PhVectorDocument &document = *_impl->drawing->document;
  const bool isDrawn =
      _impl->drawnPicture.draw(cb, now.pixels, [&](PhVectorCanvas2d &canvas) {
        if (now.isWhite)
          canvas.beginLayer();
        PhVectorDocument2d::draw(
            document, canvas,
            {static_cast<float>(now.pixels.width) / document.size.x(), 0.0f,
             0.0f, static_cast<float>(now.pixels.height) / document.size.y(),
             0.0f, 0.0f});
        if (!now.isWhite)
          return;
        // All it has, and how opaque it is there.
        const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
        PhVectorCanvas2d::Show show;
        show.tones = {white, white, white, 1.0f};
        canvas.show(canvas.endLayer(), show);
      });
  if (isDrawn)
    _impl->drawn = now;
}

void PhSvgLayerComponent::onUnload() {
  _impl->drawn.reset();
  _impl->drawnPicture.release();
  PhLayerComponent::onUnload();
}

PH_REGISTRATION {
  using Svg = PhSvgLayerComponent;
  PhType<Svg>("SvgLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "SVG")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::Label, "SVG")
      .typeMeta(
          PhMeta::ExclusiveRoles,
          phExclusiveRoles(PhShapeProvider2d::Role, PhMaterialProvider2d::Role))
      .property("picture", &Svg::picture, &Svg::setPicture)
      .meta(PhMeta::Description, "An SVG file, sharp at any size.")
      .property("singleColor", &Svg::singleColor, &Svg::setSingleColor)
      .meta(PhMeta::Description,
            "All of it in one colour, as for an icon that comes in black.")
      .property("color", &Svg::color, &Svg::setColor)
      .meta(PhMeta::EditorVisibleWhen, "singleColor")
      .meta(PhMeta::EditorVisibleEquals, "true");
}
