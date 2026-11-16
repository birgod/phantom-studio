#include "scene/composite/components/PhSpriteLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhTextureCrop2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhComponentRules.hpp"

struct PhSpriteLayerComponent::Impl {
  PhRef<PhTextureResource> texture;
  bool flipH = false;
  bool flipV = false;
  PhTextureCrop2d crop;
};

PhSpriteLayerComponent::PhSpriteLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhSpriteLayerComponent::~PhSpriteLayerComponent() = default;

void PhSpriteLayerComponent::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhSpriteLayerComponent::getTexture() const {
  return _impl->texture.shared();
}

void PhSpriteLayerComponent::setFlipHorizontal(bool flip) {
  if (_impl->flipH == flip)
    return;
  _impl->flipH = flip;
  notifyPropertyChanged("flipHorizontal");
}
void PhSpriteLayerComponent::setFlipVertical(bool flip) {
  if (_impl->flipV == flip)
    return;
  _impl->flipV = flip;
  notifyPropertyChanged("flipVertical");
}

PhTextureCrop2d PhSpriteLayerComponent::getCrop() const { return _impl->crop; }

void PhSpriteLayerComponent::setCrop(const PhTextureCrop2d &crop) {
  const PhTextureCrop2d was = _impl->crop;
  _impl->crop = crop.normalized();
  if (_impl->crop == was)
    return;
  notifyPropertyChanged("crop");
  // The rows show the edges, so each that moved says so.
  if (_impl->crop.left != was.left)
    notifyPropertyChanged("cropLeft");
  if (_impl->crop.top != was.top)
    notifyPropertyChanged("cropTop");
  if (_impl->crop.right != was.right)
    notifyPropertyChanged("cropRight");
  if (_impl->crop.bottom != was.bottom)
    notifyPropertyChanged("cropBottom");
}

#define PH_SPRITE_CROP_ACCESSORS(Name, member, opposite, property)             \
  float PhSpriteLayerComponent::getCrop##Name() const {                        \
    return _impl->crop.member;                                                 \
  }                                                                            \
  void PhSpriteLayerComponent::setCrop##Name(float crop) {                     \
    if (!PhTextureCrop2d::setEdge(_impl->crop.member, _impl->crop.opposite,    \
                                  crop))                                       \
      return;                                                                  \
    notifyPropertyChanged("crop");                                             \
    notifyPropertyChanged(property);                                           \
  }

PH_SPRITE_CROP_ACCESSORS(Left, left, right, "cropLeft")
PH_SPRITE_CROP_ACCESSORS(Top, top, bottom, "cropTop")
PH_SPRITE_CROP_ACCESSORS(Right, right, left, "cropRight")
PH_SPRITE_CROP_ACCESSORS(Bottom, bottom, top, "cropBottom")

#undef PH_SPRITE_CROP_ACCESSORS

PhTextureResource *PhSpriteLayerComponent::texture() const {
  return _impl->texture.get();
}
bool PhSpriteLayerComponent::flipHorizontal() const { return _impl->flipH; }
bool PhSpriteLayerComponent::flipVertical() const { return _impl->flipV; }
PhRectf PhSpriteLayerComponent::sourceRect() const {
  return _impl->crop.sourceRect();
}

void PhSpriteLayerComponent::onUpdateContent() {
  if (_impl->texture)
    _impl->texture->update();
}

PH_REGISTRATION {
  PhType<PhSpriteLayerComponent>("SpriteLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base_class<PhLayerComponent>()
      .type_meta(PhMeta::NodePreset, "Sprite")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .type_meta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .property("texture", &PhSpriteLayerComponent::getTexture,
                &PhSpriteLayerComponent::setTexture)
      .property(
          "flipHorizontal",
          [](const PhSpriteLayerComponent &s) { return s.flipHorizontal(); },
          [](PhSpriteLayerComponent &s, bool v) { s.setFlipHorizontal(v); })
      .property(
          "flipVertical",
          [](const PhSpriteLayerComponent &s) { return s.flipVertical(); },
          [](PhSpriteLayerComponent &s, bool v) { s.setFlipVertical(v); })
      // Edited through the flat rows below (and the viewport's crop tool); a
      // value object has no editor of its own, so it shows as no row.
      .property("crop", &PhSpriteLayerComponent::getCrop,
                &PhSpriteLayerComponent::setCrop)
      .meta(PhMeta::EditorVisible, false)
      .property("cropLeft", &PhSpriteLayerComponent::getCropLeft,
                &PhSpriteLayerComponent::setCropLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropTop", &PhSpriteLayerComponent::getCropTop,
                &PhSpriteLayerComponent::setCropTop)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropRight", &PhSpriteLayerComponent::getCropRight,
                &PhSpriteLayerComponent::setCropRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropBottom", &PhSpriteLayerComponent::getCropBottom,
                &PhSpriteLayerComponent::setCropBottom)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider");
}
