#include "scene/composite/components/PhSvgLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPictureShape2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "resource/vector/PhSvgResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

struct PhSvgLayerComponent::Impl {
  PhRef<PhSvgResource> picture;
  bool singleColor = false;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};

  // What `shape` was made of, held so that another is told from it.
  std::shared_ptr<const PhSvgResource::Drawing> drawing;
  PhShape2d shape;
  uint64_t revision = 0;
  PhImageTextureResource colors{PhTextureWrap::ClampToEdge};
  PhPictureMaterial2d material;

  void recolor() {
    material.oneColor = singleColor ? std::optional(color) : std::nullopt;
  }
};

PhSvgLayerComponent::PhSvgLayerComponent() : _impl(std::make_unique<Impl>()) {
  _impl->material.setColorsTexture(&_impl->colors);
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

const PhShape2d *PhSvgLayerComponent::shape() const { return &_impl->shape; }
PhMaterial2d *PhSvgLayerComponent::material() const { return &_impl->material; }

void PhSvgLayerComponent::onUpdateContent() {
  auto drawing = _impl->picture ? _impl->picture->drawing() : nullptr;
  if (drawing == _impl->drawing)
    return;
  // One being read again keeps what there was until it is there.
  if (!drawing && _impl->picture &&
      _impl->picture->loadStatus() == PhResourceStatus::Loading)
    return;
  _impl->drawing = std::move(drawing);
  PhPictureShape2d made;
  if (_impl->drawing) {
    made = PhPictureShape2d::make(_impl->drawing->picture,
                                  _impl->drawing->surface);
    if (made.colors) {
      _impl->colors.setImage(std::move(made.colors));
      _impl->colors.prepareGpuResources();
    }
    // As long as nobody has chosen another.
    if (auto *node = layer())
      node->setSizeIfUnauthored(_impl->drawing->picture.size);
  }
  _impl->shape = std::move(made.shape);
  _impl->shape.revision = ++_impl->revision;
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
