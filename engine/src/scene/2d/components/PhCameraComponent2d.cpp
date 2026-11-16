#include "scene/2d/components/PhCameraComponent2d.hpp"

#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/PhComponentRules.hpp"

#include <algorithm>

#include <Eigen/Geometry>

namespace {
const PhColor kGizmoColor(1.0f, 1.0f, 1.0f, 0.8f);
const PhColor kSelectedColor(1.0f, 0.6f, 0.1f, 1.0f);
} // namespace

struct PhCameraComponent2d::Impl {
  float size = 5.0f;
  PhVector2i resolution{1920, 1080};
  PhColor background{0.12f, 0.12f, 0.14f, 1.0f};
};

PhCameraComponent2d::PhCameraComponent2d() : _impl(std::make_unique<Impl>()) {}
PhCameraComponent2d::~PhCameraComponent2d() = default;

float PhCameraComponent2d::getSize() const { return _impl->size; }

void PhCameraComponent2d::setSize(float size) {
  size = std::max(size, 1e-4f);
  if (fuzzyEqual(_impl->size, size))
    return;
  _impl->size = size;
  notifyPropertyChanged("size");
}

PhVector2i PhCameraComponent2d::getResolution() const {
  return _impl->resolution;
}

void PhCameraComponent2d::setResolution(const PhVector2i &resolution) {
  const PhVector2i clamped(std::max(resolution.x(), 1),
                           std::max(resolution.y(), 1));
  if (_impl->resolution == clamped)
    return;
  _impl->resolution = clamped;
  notifyPropertyChanged("resolution");
}

PhColor PhCameraComponent2d::getBackgroundColor() const {
  return _impl->background;
}

void PhCameraComponent2d::setBackgroundColor(const PhColor &color) {
  if (_impl->background == color)
    return;
  _impl->background = color;
  notifyPropertyChanged("backgroundColor");
}

float PhCameraComponent2d::aspect() const {
  return static_cast<float>(_impl->resolution.x()) /
         static_cast<float>(_impl->resolution.y());
}

PhVector2f PhCameraComponent2d::halfExtents() const {
  return {_impl->size * aspect(), _impl->size};
}

PhMatrix4f PhCameraComponent2d::getViewMatrix() const {
  auto *node = getNode();
  if (!node)
    return PhMatrix4f::Identity();
  // Where it is and which way it turns, without the scale: a camera sees as
  // much as its size says whatever its node is scaled by.
  const PhMatrix4f world = node->getWorldMatrix();
  const float angle = std::atan2(world(1, 0), world(0, 0));
  const Eigen::Affine3f placed =
      Eigen::Translation3f(world(0, 3), world(1, 3), 0.0f) *
      Eigen::AngleAxisf(angle, Eigen::Vector3f::UnitZ());
  return PhMatrix4f(placed.inverse().matrix());
}

PhMatrix4f PhCameraComponent2d::getProjectionMatrix() const {
  const PhVector2f half = halfExtents();
  PhMatrix4f projection = PhMatrix4f::Identity();
  projection(0, 0) = 1.0f / half.x();
  projection(1, 1) = 1.0f / half.y();
  // Everything is at z = 0; the depth range is not used.
  projection(2, 2) = 0.0f;
  return projection;
}

PhMatrix4f PhCameraComponent2d::getViewProjectionMatrix() const {
  return getProjectionMatrix() * getViewMatrix();
}

PhMatrix4f
PhCameraComponent2d::getViewProjectionMatrix(float pictureAspect) const {
  const float own = aspect();
  if (!(pictureAspect > 0.0f) || !(own > 0.0f))
    return getViewProjectionMatrix();
  PhMatrix4f projection = getProjectionMatrix();
  // Wider than the frame: all of its width, less of its height; narrower:
  // the other way round.
  if (pictureAspect > own)
    projection(1, 1) *= pictureAspect / own;
  else
    projection(0, 0) *= own / pictureAspect;
  return projection * getViewMatrix();
}

PhVector2f PhCameraComponent2d::worldToPixel(const PhVector2f &world) const {
  const PhVector4f clip = PhVector4f(
      getViewProjectionMatrix() * PhVector4f(world.x(), world.y(), 0.0f, 1.0f));
  return {(clip.x() * 0.5f + 0.5f) * static_cast<float>(_impl->resolution.x()),
          (0.5f - clip.y() * 0.5f) * static_cast<float>(_impl->resolution.y())};
}

PhVector2f PhCameraComponent2d::pixelToWorld(const PhVector2f &pixel) const {
  const float ndcX =
      pixel.x() / static_cast<float>(_impl->resolution.x()) * 2.0f - 1.0f;
  const float ndcY =
      1.0f - pixel.y() / static_cast<float>(_impl->resolution.y()) * 2.0f;
  const PhVector2f half = halfExtents();
  const PhVector4f local(ndcX * half.x(), ndcY * half.y(), 0.0f, 1.0f);
  const PhVector4f world = PhVector4f(getViewMatrix().inverse() * local);
  return {world.x(), world.y()};
}

PhVector2f PhCameraComponent2d::pictureToWorld(const PhVector2f &uv,
                                               float pictureAspect) const {
  PhVector2f half = halfExtents();
  const float own = aspect();
  // Cut as getViewProjectionMatrix(aspect) cuts: wider keeps the width.
  if (pictureAspect > 0.0f && own > 0.0f) {
    if (pictureAspect > own)
      half.y() *= own / pictureAspect;
    else
      half.x() *= pictureAspect / own;
  }
  const PhVector4f local((uv.x() * 2.0f - 1.0f) * half.x(),
                         (1.0f - uv.y() * 2.0f) * half.y(), 0.0f, 1.0f);
  const PhVector4f world = PhVector4f(getViewMatrix().inverse() * local);
  return {world.x(), world.y()};
}

void PhCameraComponent2d::drawGizmo(const PhGizmo2dContext &context) {
  const PhVector2f corners[4] = {
      pixelToWorld({0.0f, 0.0f}),
      pixelToWorld({static_cast<float>(_impl->resolution.x()), 0.0f}),
      pixelToWorld({static_cast<float>(_impl->resolution.x()),
                    static_cast<float>(_impl->resolution.y())}),
      pixelToWorld({0.0f, static_cast<float>(_impl->resolution.y())})};
  PhVector3f frame[4];
  for (int i = 0; i < 4; ++i)
    frame[i] = PhVector3f(corners[i].x(), corners[i].y(), 0.0f);
  context.batch.addPolyline(frame, 4, context.selected ? 2.0f : 1.5f,
                            context.selected ? kSelectedColor : kGizmoColor,
                            true);
}

PH_REGISTRATION {
  PhType<PhCameraComponent2d>("CameraComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Camera")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::Unique, true)
      .property("size", &PhCameraComponent2d::getSize,
                &PhCameraComponent2d::setSize)
      .meta(PhMeta::Description,
            "How far it sees above and below its node, in world units (half "
            "the height of the picture)")
      .meta(PhMeta::Min, 0.0001)
      .property("resolution", &PhCameraComponent2d::getResolution,
                &PhCameraComponent2d::setResolution)
      .meta(PhMeta::Description, "The picture's width and height in pixels")
      .property("backgroundColor", &PhCameraComponent2d::getBackgroundColor,
                &PhCameraComponent2d::setBackgroundColor)
      .meta(PhMeta::Description,
            "What the picture is cleared to; transparent keeps it see-through")
      .method("worldToPixel", &PhCameraComponent2d::worldToPixel)
      .params({"world"})
      .meta(PhMeta::ReadOnly, true)
      .method("pixelToWorld", &PhCameraComponent2d::pixelToWorld)
      .params({"pixel"})
      .meta(PhMeta::ReadOnly, true)
      .method("pictureToWorld", &PhCameraComponent2d::pictureToWorld)
      .params({"uv", "pictureAspect"})
      .meta(PhMeta::ReadOnly, true);
}
