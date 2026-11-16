#include "scene/2d/components/PhSpriteComponent2d.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "render/PhSpriteMaterial2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/PhComponentRules.hpp"

#include <algorithm>

#include <Eigen/Geometry>

struct PhSpriteComponent2d::Impl {
  PhRef<PhTextureResource> texture;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  bool flipX = false;
  bool flipY = false;
  float pixelsPerUnit = 100.0f;
  PhVector2f pivot{0.5f, 0.5f};
  int sortingOrder = 0;

  PhShape2d shape = PhShape2d::rect();
  PhSpriteMaterial2d material;
  PhShapeRenderer2d renderer;
};

PhSpriteComponent2d::PhSpriteComponent2d() : _impl(std::make_unique<Impl>()) {}
PhSpriteComponent2d::~PhSpriteComponent2d() = default;

void PhSpriteComponent2d::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhSpriteComponent2d::getTexture() const {
  return _impl->texture.shared();
}

PhColor PhSpriteComponent2d::getColor() const { return _impl->color; }

void PhSpriteComponent2d::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}

bool PhSpriteComponent2d::getFlipX() const { return _impl->flipX; }

void PhSpriteComponent2d::setFlipX(bool flip) {
  if (_impl->flipX == flip)
    return;
  _impl->flipX = flip;
  notifyPropertyChanged("flipX");
}

bool PhSpriteComponent2d::getFlipY() const { return _impl->flipY; }

void PhSpriteComponent2d::setFlipY(bool flip) {
  if (_impl->flipY == flip)
    return;
  _impl->flipY = flip;
  notifyPropertyChanged("flipY");
}

float PhSpriteComponent2d::getPixelsPerUnit() const {
  return _impl->pixelsPerUnit;
}

void PhSpriteComponent2d::setPixelsPerUnit(float pixelsPerUnit) {
  pixelsPerUnit = std::max(pixelsPerUnit, 1e-3f);
  if (fuzzyEqual(_impl->pixelsPerUnit, pixelsPerUnit))
    return;
  _impl->pixelsPerUnit = pixelsPerUnit;
  notifyPropertyChanged("pixelsPerUnit");
}

PhVector2f PhSpriteComponent2d::getPivot() const { return _impl->pivot; }

void PhSpriteComponent2d::setPivot(const PhVector2f &pivot) {
  if (fuzzyEqual(_impl->pivot.x(), pivot.x()) &&
      fuzzyEqual(_impl->pivot.y(), pivot.y()))
    return;
  _impl->pivot = pivot;
  notifyPropertyChanged("pivot");
}

int PhSpriteComponent2d::getSortingOrder() const { return _impl->sortingOrder; }

void PhSpriteComponent2d::setSortingOrder(int order) {
  if (_impl->sortingOrder == order)
    return;
  _impl->sortingOrder = order;
  notifyPropertyChanged("sortingOrder");
}

PhVector2f PhSpriteComponent2d::size() const {
  PhTextureResource *texture = _impl->texture.get();
  PhGpuTexture *gpu = texture ? texture->getGpuTexture() : nullptr;
  if (!gpu || !gpu->isValid())
    return {0.0f, 0.0f};
  return {static_cast<float>(gpu->width()) / _impl->pixelsPerUnit,
          static_cast<float>(gpu->height()) / _impl->pixelsPerUnit};
}

std::optional<PhRectf> PhSpriteComponent2d::localBounds() const {
  const PhVector2f extent = size();
  if (extent.x() <= 0.0f || extent.y() <= 0.0f)
    return std::nullopt;
  return PhRectf(-_impl->pivot.x() * extent.x(), -_impl->pivot.y() * extent.y(),
                 extent.x(), extent.y());
}

void PhSpriteComponent2d::draw2d(const PhDraw2dContext &context) {
  auto *node = getNode();
  PhTextureResource *texture = _impl->texture.get();
  if (!node || !texture)
    return;
  const std::optional<PhRectf> bounds = localBounds();
  if (!bounds)
    return;

  PhShapeDraw2d draw;
  draw.shape = &_impl->shape;
  draw.material = &_impl->material;
  // The unit square stretched over the picture's rectangle in the node.
  const Eigen::Affine3f place =
      Eigen::Translation3f(bounds->x(), bounds->y(), 0.0f) *
      Eigen::Scaling(bounds->width(), bounds->height(), 1.0f);
  draw.mvp = context.viewProjection * node->getWorldMatrix() *
             PhMatrix4f(place.matrix());
  draw.texture = texture->getGpuTexture();
  draw.sampler = texture->getGpuSampler();
  draw.flipHorizontal = _impl->flipX;
  draw.flipVertical = _impl->flipY;
  draw.tint = _impl->color;
  draw.colorFormat = context.colorFormat;
  draw.sampleCount = context.sampleCount;
  _impl->renderer.draw(context.commandBuffer, draw);
}

bool PhSpriteComponent2d::hasLiveContent() const {
  PhTextureResource *texture = _impl->texture.get();
  return texture && texture->isLive();
}

void PhSpriteComponent2d::onUpdateContent() {
  if (PhTextureResource *texture = _impl->texture.get())
    texture->update();
}

void PhSpriteComponent2d::onStop() {
  PhComponent2d::onStop();
  _impl->renderer.release();
}

PH_REGISTRATION {
  PhType<PhSpriteComponent2d>("SpriteComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Sprite")
      .type_meta(PhMeta::PresetCategory, "2D")
      .property("texture", &PhSpriteComponent2d::getTexture,
                &PhSpriteComponent2d::setTexture)
      .property("color", &PhSpriteComponent2d::getColor,
                &PhSpriteComponent2d::setColor)
      .meta(PhMeta::Description, "Multiplied into the picture")
      .property("flipX", &PhSpriteComponent2d::getFlipX,
                &PhSpriteComponent2d::setFlipX)
      .property("flipY", &PhSpriteComponent2d::getFlipY,
                &PhSpriteComponent2d::setFlipY)
      .property("pixelsPerUnit", &PhSpriteComponent2d::getPixelsPerUnit,
                &PhSpriteComponent2d::setPixelsPerUnit)
      .meta(PhMeta::Description,
            "How many of the picture's pixels make one world unit")
      .meta(PhMeta::Min, 0.001)
      .property("pivot", &PhSpriteComponent2d::getPivot,
                &PhSpriteComponent2d::setPivot)
      .meta(PhMeta::Description,
            "The point of the picture on the node's origin: 0..1 across it, "
            "from the bottom-left")
      .property("sortingOrder", &PhSpriteComponent2d::getSortingOrder,
                &PhSpriteComponent2d::setSortingOrder)
      .meta(PhMeta::Description,
            "Lower draws first; equal orders keep the hierarchy's order")
      .readonly_property("size", &PhSpriteComponent2d::size);
}
