#include "PhPanoramicCameraComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhReflection.hpp"
#include "PhRenderTextureResource.hpp"
#include "PhResourceClaim.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

// White, and the same orange every other selected gizmo uses.
const PhColor CAMERA_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor CAMERA_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float GIZMO_WIDTH_PX = 2.0f;
// It sees in every direction, so the gizmo is a sphere of latitude rings rather
// than a frustum: there is no cone to draw.
constexpr float GIZMO_RADIUS_PX = 18.0f;
constexpr int GIZMO_SEGMENTS = 32;
constexpr float GIZMO_FALLBACK_WORLD = 0.3f;

} // namespace

struct PhPanoramicCameraComponent3d::Impl {
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  int faceSize = 1024;
  float nearPlane = 0.1f;
  float farPlane = 1000.0f;
  PhColor backgroundColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  PhResourceClaim<PhRenderTextureResource> target;
  bool active = false;
};

PhPanoramicCameraComponent3d::PhPanoramicCameraComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhPanoramicCameraComponent3d::~PhPanoramicCameraComponent3d() = default;

void PhPanoramicCameraComponent3d::setLayout(PhEnvironmentLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  notifyPropertyChanged("layout");
}

PhEnvironmentLayout PhPanoramicCameraComponent3d::getLayout() const {
  return _impl->layout;
}

void PhPanoramicCameraComponent3d::setFaceSize(int size) {
  const int clamped = std::clamp(size, 16, 4096);
  if (_impl->faceSize == clamped)
    return;
  _impl->faceSize = clamped;
  notifyPropertyChanged("faceSize");
}

int PhPanoramicCameraComponent3d::getFaceSize() const {
  return _impl->faceSize;
}

void PhPanoramicCameraComponent3d::setNearPlane(float nearPlane) {
  const float clamped = std::max(nearPlane, 1e-4f);
  if (_impl->nearPlane == clamped)
    return;
  _impl->nearPlane = clamped;
  notifyPropertyChanged("nearPlane");
}

float PhPanoramicCameraComponent3d::getNearPlane() const {
  return _impl->nearPlane;
}

void PhPanoramicCameraComponent3d::setFarPlane(float farPlane) {
  if (_impl->farPlane == farPlane)
    return;
  _impl->farPlane = farPlane;
  notifyPropertyChanged("farPlane");
}

float PhPanoramicCameraComponent3d::getFarPlane() const {
  return _impl->farPlane;
}

void PhPanoramicCameraComponent3d::setBackgroundColor(const PhColor &color) {
  if (_impl->backgroundColor == color)
    return;
  _impl->backgroundColor = color;
  notifyPropertyChanged("backgroundColor");
}

PhColor PhPanoramicCameraComponent3d::getBackgroundColor() const {
  return _impl->backgroundColor;
}

void PhPanoramicCameraComponent3d::setTargetTexture(
    PhSharedRef<PhRenderTextureResource> texture) {
  if (_impl->target.shared() == texture.shared())
    return;
  _impl->target.set(texture.shared());
  _impl->target.setActive(_impl->active);
  notifyPropertyChanged("targetTexture");
}

PhSharedRef<PhRenderTextureResource>
PhPanoramicCameraComponent3d::getTargetTexture() const {
  return _impl->target.shared();
}

void PhPanoramicCameraComponent3d::onLoad() {
  _impl->active = true;
  _impl->target.setActive(true);
}

void PhPanoramicCameraComponent3d::onUnload() {
  _impl->active = false;
  _impl->target.setActive(false);
}

void PhPanoramicCameraComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!getNode())
    return;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));
  const PhColor &color =
      context.selected ? CAMERA_SELECTED_COLOR : CAMERA_COLOR;

  // Screen-sized, like the light marker: it marks a place, and a place has no
  // size of its own.
  const float perPixel = context.worldPerPixel(origin);
  const float radius =
      (perPixel > 0.0f ? perPixel * GIZMO_RADIUS_PX : GIZMO_FALLBACK_WORLD);

  // Three rings rather than one: a single camera-facing circle would read as a
  // light. What this sees is a sphere, and three great circles say sphere.
  context.batch.addCircle(origin, context.cameraRight, context.cameraUp, radius,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
  context.batch.addCircle(origin, PhVector3f(1.0f, 0.0f, 0.0f),
                          PhVector3f(0.0f, 0.0f, 1.0f), radius * 0.75f,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
  context.batch.addCircle(origin, PhVector3f(1.0f, 0.0f, 0.0f),
                          PhVector3f(0.0f, 1.0f, 0.0f), radius * 0.75f,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
}

float PhPanoramicCameraComponent3d::pick(const PhPickContext &context) const {
  if (!getNode())
    return -1.0f;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));

  // Picked at the size it is drawn, in pixels; see PhLightComponent3d::pick.
  const auto clip = context.viewProjection *
                    PhVector4f(origin.x(), origin.y(), origin.z(), 1.0f);
  const float w = clip(3);
  if (w <= 0.0f)
    return -1.0f;

  const PhVector2f screen((clip(0) / w * 0.5f + 0.5f) * context.viewportWidth,
                          (0.5f - clip(1) / w * 0.5f) * context.viewportHeight);
  if ((context.cursor - screen).norm() > GIZMO_RADIUS_PX)
    return -1.0f;

  const float t = (origin - context.rayOrigin).dot(context.rayDirection);
  return t > 0.0f ? t : -1.0f;
}

// A marquee takes it by where it stands: the node's origin, where its gizmo is
// centred.
bool PhPanoramicCameraComponent3d::pickRect(
    const PhRectPickContext &context) const {
  if (!getNode())
    return false;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

PH_REGISTRATION {
  PhType<PhPanoramicCameraComponent3d>("PanoramicCameraComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Panoramic Camera")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .property(
          "layout",
          [](const PhPanoramicCameraComponent3d &c) {
            return static_cast<int>(c.getLayout());
          },
          [](PhPanoramicCameraComponent3d &c, int v) {
            c.setLayout(static_cast<PhEnvironmentLayout>(v));
          })
      .meta(PhMeta::Enum, "EnvironmentLayout")
      .property("faceSize", &PhPanoramicCameraComponent3d::getFaceSize,
                &PhPanoramicCameraComponent3d::setFaceSize)
      .property("nearPlane", &PhPanoramicCameraComponent3d::getNearPlane,
                &PhPanoramicCameraComponent3d::setNearPlane)
      .property("farPlane", &PhPanoramicCameraComponent3d::getFarPlane,
                &PhPanoramicCameraComponent3d::setFarPlane)
      .property("backgroundColor",
                &PhPanoramicCameraComponent3d::getBackgroundColor,
                &PhPanoramicCameraComponent3d::setBackgroundColor)
      .property("targetTexture",
                &PhPanoramicCameraComponent3d::getTargetTexture,
                &PhPanoramicCameraComponent3d::setTargetTexture);
}
