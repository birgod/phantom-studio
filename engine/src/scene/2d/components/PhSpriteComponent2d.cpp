#include "scene/2d/components/PhSpriteComponent2d.hpp"

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhSpriteBatch2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <typeinfo>

#include <Eigen/Geometry>

struct PhSpriteComponent2d::Impl {
  PhRef<PhTextureResource> texture;
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  bool flipX = false;
  bool flipY = false;
  float pixelsPerUnit = 100.0f;
  PhVector2f pivot{0.5f, 0.5f};
  int sortingOrder = 0;
};

PhSpriteComponent2d::PhSpriteComponent2d() : _impl(std::make_unique<Impl>()) {}
PhSpriteComponent2d::~PhSpriteComponent2d() = default;

void PhSpriteComponent2d::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhSpriteComponent2d::texture() const {
  return _impl->texture.shared();
}

PhColor PhSpriteComponent2d::color() const { return _impl->color; }

void PhSpriteComponent2d::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}

bool PhSpriteComponent2d::flipX() const { return _impl->flipX; }

void PhSpriteComponent2d::setFlipX(bool flip) {
  if (_impl->flipX == flip)
    return;
  _impl->flipX = flip;
  notifyPropertyChanged("flipX");
}

bool PhSpriteComponent2d::flipY() const { return _impl->flipY; }

void PhSpriteComponent2d::setFlipY(bool flip) {
  if (_impl->flipY == flip)
    return;
  _impl->flipY = flip;
  notifyPropertyChanged("flipY");
}

float PhSpriteComponent2d::pixelsPerUnit() const {
  return _impl->pixelsPerUnit;
}

void PhSpriteComponent2d::setPixelsPerUnit(float pixelsPerUnit) {
  pixelsPerUnit = std::max(pixelsPerUnit, 1e-3f);
  if (fuzzyEqual(_impl->pixelsPerUnit, pixelsPerUnit))
    return;
  _impl->pixelsPerUnit = pixelsPerUnit;
  notifyPropertyChanged("pixelsPerUnit");
}

PhVector2f PhSpriteComponent2d::pivot() const { return _impl->pivot; }

void PhSpriteComponent2d::setPivot(const PhVector2f &pivot) {
  if (fuzzyEqual(_impl->pivot.x(), pivot.x()) &&
      fuzzyEqual(_impl->pivot.y(), pivot.y()))
    return;
  _impl->pivot = pivot;
  notifyPropertyChanged("pivot");
}

int PhSpriteComponent2d::sortingOrder() const { return _impl->sortingOrder; }

void PhSpriteComponent2d::setSortingOrder(int order) {
  if (_impl->sortingOrder == order)
    return;
  _impl->sortingOrder = order;
  notifyPropertyChanged("sortingOrder");
}

PhVector2f PhSpriteComponent2d::size() const {
  const PhVector2i pixels = pictureSize();
  const PhRectf whole = shown().whole(pixels);
  return {static_cast<float>(pixels.x()) * whole.width() / _impl->pixelsPerUnit,
          static_cast<float>(pixels.y()) * whole.height() /
              _impl->pixelsPerUnit};
}

PhVector2i PhSpriteComponent2d::pictureSize() const {
  PhTextureResource *texture = _impl->texture.get();
  PhGpuTexture *gpu = texture ? texture->gpuTexture() : nullptr;
  if (!gpu || !gpu->isValid())
    return {0, 0};
  return {static_cast<int>(gpu->width()), static_cast<int>(gpu->height())};
}

// The picture's first row is drawn at the top (PhShape2d::rect).
PhVector2f PhSpriteComponent2d::pixelToLocal(const PhVector2f &pixel) const {
  const PhVector2i pixels = pictureSize();
  if (pixels.x() <= 0 || pixels.y() <= 0)
    return {0.0f, 0.0f};
  const PhRectf whole = shown().whole(pixels);
  if (whole.isEmpty())
    return {0.0f, 0.0f};
  float u =
      (pixel.x() / static_cast<float>(pixels.x()) - whole.x()) / whole.width();
  float v = 1.0f - (pixel.y() / static_cast<float>(pixels.y()) - whole.y()) /
                       whole.height();
  if (_impl->flipX)
    u = 1.0f - u;
  if (_impl->flipY)
    v = 1.0f - v;
  const PhVector2f extent = size();
  return {(u - _impl->pivot.x()) * extent.x(),
          (v - _impl->pivot.y()) * extent.y()};
}

PhVector2f PhSpriteComponent2d::localToPixel(const PhVector2f &local) const {
  const PhVector2i pixels = pictureSize();
  const PhVector2f extent = size();
  if (pixels.x() <= 0 || pixels.y() <= 0 || extent.x() <= 0.0f ||
      extent.y() <= 0.0f)
    return {0.0f, 0.0f};
  float u = local.x() / extent.x() + _impl->pivot.x();
  float v = local.y() / extent.y() + _impl->pivot.y();
  if (_impl->flipX)
    u = 1.0f - u;
  if (_impl->flipY)
    v = 1.0f - v;
  const PhRectf whole = shown().whole(pixels);
  return {(whole.x() + u * whole.width()) * static_cast<float>(pixels.x()),
          (whole.y() + (1.0f - v) * whole.height()) *
              static_cast<float>(pixels.y())};
}

PhVector2f PhSpriteComponent2d::pixelToWorld(const PhVector2f &pixel) const {
  const PhVector2f local = pixelToLocal(pixel);
  auto *owner = node();
  if (!owner)
    return local;
  const PhMatrix4f world = owner->worldMatrix();
  return {world(0, 0) * local.x() + world(0, 1) * local.y() + world(0, 3),
          world(1, 0) * local.x() + world(1, 1) * local.y() + world(1, 3)};
}

PhVector2f PhSpriteComponent2d::worldToPixel(const PhVector2f &world) const {
  auto *owner = node();
  return localToPixel(owner ? owner->worldToLocal(world) : world);
}

std::optional<PhRectf> PhSpriteComponent2d::localBounds() const {
  const PhVector2f extent = size();
  if (extent.x() <= 0.0f || extent.y() <= 0.0f)
    return std::nullopt;
  return PhRectf(-_impl->pivot.x() * extent.x(), -_impl->pivot.y() * extent.y(),
                 extent.x(), extent.y());
}

void PhSpriteComponent2d::draw2d(const PhDraw2dContext &context) {
  auto *owner = node();
  PhTextureResource *texture = _impl->texture.get();
  if (!owner || !texture)
    return;
  const PhVector2i pixels = pictureSize();
  const PhRectf source = shown().source(pixels);
  const auto whole = localBounds();
  if (!whole || source.isEmpty())
    return;
  // What was trimmed off it is not drawn, and is no part of the sheet.
  const PhRectf bounds =
      source == shown().whole(pixels)
          ? *whole
          : PhRectf::fromMinMax(
                pixelToLocal(
                    {source.min().x() * static_cast<float>(pixels.x()),
                     source.min().y() * static_cast<float>(pixels.y())}),
                pixelToLocal(
                    {source.max().x() * static_cast<float>(pixels.x()),
                     source.max().y() * static_cast<float>(pixels.y())}));

  PhSpriteBatch2d::Sprite sprite;
  // The unit square stretched over the picture's rectangle in the node.
  const Eigen::Affine3f place =
      Eigen::Translation3f(bounds.x(), bounds.y(), 0.0f) *
      Eigen::Scaling(bounds.width(), bounds.height(), 1.0f);
  sprite.mvp =
      context.viewProjection * context.world * PhMatrix4f(place.matrix());
  sprite.texture = texture->gpuTexture();
  sprite.sampler = texture->gpuSampler();
  sprite.flipHorizontal = _impl->flipX;
  sprite.flipVertical = _impl->flipY;
  sprite.source = source;
  sprite.tint = _impl->color;
  context.sprites.add(sprite);
}

bool PhSpriteComponent2d::hasLiveContent() const {
  PhTextureResource *texture = _impl->texture.get();
  return texture && texture->isDrawnAnew();
}

void PhSpriteComponent2d::onUpdateContent() {
  if (PhTextureResource *texture = _impl->texture.get())
    texture->update();
}

bool PhSpriteComponent2d::isAtRest(Pass pass) const {
  if (typeid(*this) != typeid(PhSpriteComponent2d))
    return false;
  return pass == Pass::Update
             ? playsNothing()
             : pass == Pass::Content || pass == Pass::LiveContent;
}

PH_REGISTRATION {
  PhType<PhSpriteComponent2d> type("SpriteComponent2d");
  type.module("Scene2d")
      .constructor<>()
      .base<PhComponent2d>()
      .typeMeta(PhMeta::NodePreset, "Sprite")
      .typeMeta(PhMeta::PresetCategory, "2D")
      .property("texture", &PhSpriteComponent2d::texture,
                &PhSpriteComponent2d::setTexture)
      .property("color", &PhSpriteComponent2d::color,
                &PhSpriteComponent2d::setColor)
      .meta(PhMeta::Description, "Multiplied into the picture")
      .property("flipX", &PhSpriteComponent2d::flipX,
                &PhSpriteComponent2d::setFlipX)
      .property("flipY", &PhSpriteComponent2d::flipY,
                &PhSpriteComponent2d::setFlipY)
      .property("pixelsPerUnit", &PhSpriteComponent2d::pixelsPerUnit,
                &PhSpriteComponent2d::setPixelsPerUnit)
      .meta(PhMeta::Description,
            "How many of the picture's pixels make one world unit")
      .meta(PhMeta::Min, 0.001)
      .property("pivot", &PhSpriteComponent2d::pivot,
                &PhSpriteComponent2d::setPivot)
      .meta(PhMeta::Description,
            "The point of the picture on the node's origin: 0..1 across it, "
            "from the bottom-left")
      .property("sortingOrder", &PhSpriteComponent2d::sortingOrder,
                &PhSpriteComponent2d::setSortingOrder)
      .meta(PhMeta::Description,
            "Lower draws first; equal orders keep the hierarchy's order")
      .readOnlyProperty("size", &PhSpriteComponent2d::size)
      .method("pixelToWorld", &PhSpriteComponent2d::pixelToWorld)
      .params({"pixel"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "A pixel of the picture (x right, y down from its top-left) in "
            "the world")
      .method("worldToPixel", &PhSpriteComponent2d::worldToPixel)
      .params({"world"})
      .meta(PhMeta::ReadOnly);
  phRegisterSpriteSheet(type);
}
