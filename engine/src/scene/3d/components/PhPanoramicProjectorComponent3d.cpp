#include "PhPanoramicProjectorComponent3d.hpp"
#include "PhCubeFace.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

const PhColor PROJECTOR_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor PROJECTOR_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float GIZMO_WIDTH_PX = 2.0f;
constexpr float GIZMO_RADIUS_PX = 16.0f;
constexpr int GIZMO_SEGMENTS = 32;
constexpr float GIZMO_FALLBACK_WORLD = 0.25f;
constexpr int MARKER_RAY_COUNT = 12;

} // namespace

struct PhPanoramicProjectorComponent3d::Impl {
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  PhResourceRef<PhTextureResource> texture;
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  float range = 20.0f;
  bool active = false;
};

PhPanoramicProjectorComponent3d::PhPanoramicProjectorComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhPanoramicProjectorComponent3d::~PhPanoramicProjectorComponent3d() = default;

void PhPanoramicProjectorComponent3d::setLayout(PhEnvironmentLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  notifyPropertyChanged("layout");
}

PhEnvironmentLayout PhPanoramicProjectorComponent3d::getLayout() const {
  return _impl->layout;
}

void PhPanoramicProjectorComponent3d::setTexture(
    PhSharedRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  _impl->texture.setActive(_impl->active);
  notifyPropertyChanged("texture");
}

PhSharedRef<PhTextureResource>
PhPanoramicProjectorComponent3d::getTexture() const {
  return _impl->texture.shared();
}

void PhPanoramicProjectorComponent3d::setColor(const PhColor &color) {
  if (_impl->color == color)
    return;
  _impl->color = color;
  notifyPropertyChanged("color");
}

PhColor PhPanoramicProjectorComponent3d::getColor() const {
  return _impl->color;
}

void PhPanoramicProjectorComponent3d::setIntensity(float intensity) {
  const float clamped = std::max(intensity, 0.0f);
  if (_impl->intensity == clamped)
    return;
  _impl->intensity = clamped;
  notifyPropertyChanged("intensity");
}

float PhPanoramicProjectorComponent3d::getIntensity() const {
  return _impl->intensity;
}

void PhPanoramicProjectorComponent3d::setRange(float range) {
  const float clamped = std::max(range, 0.01f);
  if (_impl->range == clamped)
    return;
  _impl->range = clamped;
  notifyPropertyChanged("range");
}

float PhPanoramicProjectorComponent3d::getRange() const { return _impl->range; }

bool PhPanoramicProjectorComponent3d::getLightData(
    PhLightRenderData &out) const {
  if (!getNode())
    return false;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  out.kind = PhLightKind::PanoramicProjector;
  out.position = {world(0, 3), world(1, 3), world(2, 3)};
  out.direction =
      PhVector3f(world(0, 2), world(1, 2), world(2, 2)).normalized();
  out.color = _impl->color;
  out.intensity = _impl->intensity;
  out.range = _impl->range;
  out.cookieLayout = static_cast<int32_t>(_impl->layout);

  // World -> the projector's own frame. A layout is written about an up axis,
  // so which way the device is turned decides where in its image a direction
  // falls. Rotation only: the position is taken out separately.
  PhMatrix4f toLocal = PhMatrix4f::Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      toLocal(r, c) = world(c, r);
  out.frustum = toLocal;
  return true;
}

uint32_t PhPanoramicProjectorComponent3d::depthMapCount() const {
  return PhCubeFace::Count;
}

bool PhPanoramicProjectorComponent3d::getDepthMapMatrix(const PhAABB &,
                                                        uint32_t index,
                                                        PhMatrix4f &out) const {
  if (!getNode())
    return false;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  const PhVector3f position(world(0, 3), world(1, 3), world(2, 3));
  // The near plane has to be the one the shading assumes when it reconstructs
  // the depth, not one of this component's choosing.
  out = PhCubeFace::viewProjection(
      index, position, phPointShadowNear(_impl->range), _impl->range);
  return true;
}

PhGpuTexture *PhPanoramicProjectorComponent3d::getCookieTexture() const {
  auto *texture = _impl->texture.get();
  if (!texture || !texture->isGpuReady())
    return nullptr;
  return texture->getGpuTexture();
}

void PhPanoramicProjectorComponent3d::onLoad() {
  _impl->active = true;
  _impl->texture.setActive(true);
}

void PhPanoramicProjectorComponent3d::onUnload() {
  _impl->active = false;
  _impl->texture.setActive(false);
}

void PhPanoramicProjectorComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!getNode())
    return;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));
  const PhColor &color =
      context.selected ? PROJECTOR_SELECTED_COLOR : PROJECTOR_COLOR;

  const float perPixel = context.worldPerPixel(origin);
  const float radius =
      perPixel > 0.0f ? perPixel * GIZMO_RADIUS_PX : GIZMO_FALLBACK_WORLD;

  // A ring with rays leaving it all the way round: it throws everywhere, and
  // there is no cone or frustum to draw. More rays than a lamp's marker, so the
  // two do not read as the same thing.
  context.batch.addCircle(origin, context.cameraRight, context.cameraUp, radius,
                          GIZMO_WIDTH_PX, color, GIZMO_SEGMENTS);
  for (int i = 0; i < MARKER_RAY_COUNT; ++i) {
    const float angle = i * 2.0f * std::numbers::pi_v<float> / MARKER_RAY_COUNT;
    const PhVector3f dir = context.cameraRight * std::cos(angle) +
                           context.cameraUp * std::sin(angle);
    context.batch.addLine(origin + dir * (radius * 1.2f),
                          origin + dir * (radius * 1.9f), GIZMO_WIDTH_PX,
                          color);
  }

  if (!context.selected)
    return;
  // How far it carries, as a ring facing the viewer -- the same way a point
  // light shows its range.
  context.batch.addCircle(origin, context.cameraRight, context.cameraUp,
                          _impl->range, GIZMO_WIDTH_PX, color, 48);
}

float PhPanoramicProjectorComponent3d::pick(
    const PhPickContext &context) const {
  if (!getNode())
    return -1.0f;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  const PhVector3f origin(world(0, 3), world(1, 3), world(2, 3));

  const auto clip = context.viewProjection *
                    PhVector4f(origin.x(), origin.y(), origin.z(), 1.0f);
  const float w = clip(3);
  if (w <= 0.0f)
    return -1.0f;

  const PhVector2f screen((clip(0) / w * 0.5f + 0.5f) * context.viewportWidth,
                          (0.5f - clip(1) / w * 0.5f) * context.viewportHeight);
  if ((context.cursor - screen).norm() > GIZMO_RADIUS_PX * 1.9f)
    return -1.0f;

  const float t = (origin - context.rayOrigin).dot(context.rayDirection);
  return t > 0.0f ? t : -1.0f;
}

PH_REGISTRATION {
  PhType<PhPanoramicProjectorComponent3d>("PanoramicProjectorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhLightSource3d>()
      .type_meta(PhMeta::NodePreset, "Panoramic Projector")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .property(
          "layout",
          [](const PhPanoramicProjectorComponent3d &p) {
            return static_cast<int>(p.getLayout());
          },
          [](PhPanoramicProjectorComponent3d &p, int v) {
            p.setLayout(static_cast<PhEnvironmentLayout>(v));
          })
      .meta(PhMeta::Enum, "EnvironmentLayout")
      .property("texture", &PhPanoramicProjectorComponent3d::getTexture,
                &PhPanoramicProjectorComponent3d::setTexture)
      .property("color", &PhPanoramicProjectorComponent3d::getColor,
                &PhPanoramicProjectorComponent3d::setColor)
      .property("intensity", &PhPanoramicProjectorComponent3d::getIntensity,
                &PhPanoramicProjectorComponent3d::setIntensity)
      .property("range", &PhPanoramicProjectorComponent3d::getRange,
                &PhPanoramicProjectorComponent3d::setRange);
}
