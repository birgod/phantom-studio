#include "PhSpriteComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTextureCrop2d.hpp"
#include "PhTextureResource.hpp"

struct PhSpriteComponent2d::Impl {
  PhResourceClaim<PhTextureResource> texture;
  bool flipH = false;
  bool flipV = false;
  PhTextureCrop2d crop;
};

PhSpriteComponent2d::PhSpriteComponent2d() : _impl(std::make_unique<Impl>()) {}
PhSpriteComponent2d::~PhSpriteComponent2d() = default;

void PhSpriteComponent2d::setTexture(PhSharedRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  notifyPropertyChanged("texture");
}

PhSharedRef<PhTextureResource> PhSpriteComponent2d::getTexture() const {
  return _impl->texture.shared();
}

void PhSpriteComponent2d::setFlipHorizontal(bool flip) {
  if (_impl->flipH == flip)
    return;
  _impl->flipH = flip;
  notifyPropertyChanged("flipHorizontal");
}
void PhSpriteComponent2d::setFlipVertical(bool flip) {
  if (_impl->flipV == flip)
    return;
  _impl->flipV = flip;
  notifyPropertyChanged("flipVertical");
}

PhTextureCrop2d PhSpriteComponent2d::getCrop() const { return _impl->crop; }

void PhSpriteComponent2d::setCrop(const PhTextureCrop2d &crop) {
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

#define PH_SPRITE_CROP_ACCESSORS(Name, member, opposite, property)            \
  float PhSpriteComponent2d::getCrop##Name() const {                           \
    return _impl->crop.member;                                                 \
  }                                                                            \
  void PhSpriteComponent2d::setCrop##Name(float crop) {                        \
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

PhTextureResource *PhSpriteComponent2d::texture() const {
  return _impl->texture.get();
}
bool PhSpriteComponent2d::flipHorizontal() const { return _impl->flipH; }
bool PhSpriteComponent2d::flipVertical() const { return _impl->flipV; }
PhRectf PhSpriteComponent2d::sourceRect() const {
  return _impl->crop.sourceRect();
}

void PhSpriteComponent2d::onUpdateContent() {
  if (_impl->texture)
    _impl->texture->update();
}

void PhSpriteComponent2d::onLoad() { _impl->texture.setActive(true); }
void PhSpriteComponent2d::onUnload() { _impl->texture.setActive(false); }

PH_REGISTRATION {
  PhType<PhSpriteComponent2d>("SpriteComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Sprite")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .property("texture", &PhSpriteComponent2d::getTexture,
                &PhSpriteComponent2d::setTexture)
      .property(
          "flipHorizontal",
          [](const PhSpriteComponent2d &s) { return s.flipHorizontal(); },
          [](PhSpriteComponent2d &s, bool v) { s.setFlipHorizontal(v); })
      .property(
          "flipVertical",
          [](const PhSpriteComponent2d &s) { return s.flipVertical(); },
          [](PhSpriteComponent2d &s, bool v) { s.setFlipVertical(v); })
      // Edited through the flat rows below (and the viewport's crop tool); a
      // value object has no editor of its own, so it shows as no row.
      .property("crop", &PhSpriteComponent2d::getCrop,
                &PhSpriteComponent2d::setCrop)
      .meta(PhMeta::EditorVisible, false)
      .property("cropLeft", &PhSpriteComponent2d::getCropLeft,
                &PhSpriteComponent2d::setCropLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropTop", &PhSpriteComponent2d::getCropTop,
                &PhSpriteComponent2d::setCropTop)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropRight", &PhSpriteComponent2d::getCropRight,
                &PhSpriteComponent2d::setCropRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropBottom", &PhSpriteComponent2d::getCropBottom,
                &PhSpriteComponent2d::setCropBottom)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider");
}
