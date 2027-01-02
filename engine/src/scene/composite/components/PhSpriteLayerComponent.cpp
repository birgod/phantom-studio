#include "scene/composite/components/PhSpriteLayerComponent.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhTextureCrop2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"

#include <typeinfo>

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

PhRef<PhTextureResource> PhSpriteLayerComponent::texture() const {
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

PhTextureCrop2d PhSpriteLayerComponent::crop() const { return _impl->crop; }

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
  float PhSpriteLayerComponent::crop##Name() const {                           \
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

PhTextureResource *PhSpriteLayerComponent::providedTexture() const {
  return _impl->texture.get();
}
bool PhSpriteLayerComponent::flipHorizontal() const { return _impl->flipH; }
bool PhSpriteLayerComponent::flipVertical() const { return _impl->flipV; }
PhVector2i PhSpriteLayerComponent::pictureSize() const {
  const PhGpuTexture *picture =
      _impl->texture ? _impl->texture->gpuTexture() : nullptr;
  if (!picture || !picture->isValid())
    return {0, 0};
  return {static_cast<int>(picture->width()),
          static_cast<int>(picture->height())};
}
PhRectf PhSpriteLayerComponent::wholeRect() const {
  const PhRectf whole = uncropped(), kept = _impl->crop.sourceRect();
  return {whole.x() + kept.x() * whole.width(),
          whole.y() + kept.y() * whole.height(), kept.width() * whole.width(),
          kept.height() * whole.height()};
}
PhRectf PhSpriteLayerComponent::sourceRect() const {
  const PhRectf whole = wholeRect();
  if (!isTrimmed())
    return whole;
  const PhRectf part = whole.intersected(shown().source(pictureSize()));
  return part.isEmpty() ? PhRectf(whole.position, {0.0f, 0.0f}) : part;
}
PhRectf PhSpriteLayerComponent::contentRect() const {
  const PhRectf whole = wholeRect(), part = sourceRect();
  if (whole.isEmpty()) // nothing to see, and so nothing to stretch
    return {0.0f, 0.0f, 0.0f, 0.0f};
  if (!isTrimmed())
    return {0.0f, 0.0f, 1.0f, 1.0f};
  const float width = part.width() / whole.width();
  const float height = part.height() / whole.height();
  const float left = (part.x() - whole.x()) / whole.width();
  const float top = (part.y() - whole.y()) / whole.height();
  return {_impl->flipH ? 1.0f - left - width : left,
          _impl->flipV ? 1.0f - top - height : top, width, height};
}
PhRectf PhSpriteLayerComponent::uncropped() const {
  return shown().whole(pictureSize());
}
bool PhSpriteLayerComponent::isTrimmed() const {
  const PhVector2i pixels = pictureSize();
  return shown().source(pixels) != shown().whole(pixels);
}

bool PhSpriteLayerComponent::isAtRest(Pass pass) const {
  return pass == Pass::Update && playsNothing() &&
         typeid(*this) == typeid(PhSpriteLayerComponent);
}

void PhSpriteLayerComponent::onUpdateContent() {
  if (_impl->texture)
    _impl->texture->update();
}

PH_REGISTRATION {
  PhType<PhSpriteLayerComponent> type("SpriteLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Sprite")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .property("texture", &PhSpriteLayerComponent::texture,
                &PhSpriteLayerComponent::setTexture)
      .property("flipHorizontal", &PhSpriteLayerComponent::flipHorizontal,
                &PhSpriteLayerComponent::setFlipHorizontal)
      .property("flipVertical", &PhSpriteLayerComponent::flipVertical,
                &PhSpriteLayerComponent::setFlipVertical)
      // Edited through the flat rows below (and the viewport's crop tool); a
      // value object has no editor of its own, so it shows as no row.
      .property("crop", &PhSpriteLayerComponent::crop,
                &PhSpriteLayerComponent::setCrop)
      .meta(PhMeta::EditorVisible, false)
      .property("cropLeft", &PhSpriteLayerComponent::cropLeft,
                &PhSpriteLayerComponent::setCropLeft)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropTop", &PhSpriteLayerComponent::cropTop,
                &PhSpriteLayerComponent::setCropTop)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropRight", &PhSpriteLayerComponent::cropRight,
                &PhSpriteLayerComponent::setCropRight)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropBottom", &PhSpriteLayerComponent::cropBottom,
                &PhSpriteLayerComponent::setCropBottom)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider");
  phRegisterSpriteSheet(type);
}
