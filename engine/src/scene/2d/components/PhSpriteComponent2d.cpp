#include "PhSpriteComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTextureResource.hpp"

struct PhSpriteComponent2d::Impl {
  PhResourceRef<PhTextureResource> texture;
  bool flipH = false;
  bool flipV = false;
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

PhTextureResource *PhSpriteComponent2d::texture() const {
  return _impl->texture.get();
}
bool PhSpriteComponent2d::flipHorizontal() const { return _impl->flipH; }
bool PhSpriteComponent2d::flipVertical() const { return _impl->flipV; }

void PhSpriteComponent2d::updateTextures() {
  if (_impl->texture)
    _impl->texture->update();
}

void PhSpriteComponent2d::onLoad() { _impl->texture.setActive(true); }
void PhSpriteComponent2d::onUnload() { _impl->texture.setActive(false); }

PH_REGISTRATION {
  PhType<PhSpriteComponent2d>("PhSpriteComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Sprite")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "PhRendererComponent2d")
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
          [](PhSpriteComponent2d &s, bool v) { s.setFlipVertical(v); });
}
