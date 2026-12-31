#include "scene/3d/components/PhLightComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

// White, and the same orange the camera gizmo uses when selected, so a
// selection reads the same whatever kind of object it is.
const PhColor LIGHT_COLOR{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor LIGHT_SELECTED_COLOR{1.0f, 0.6f, 0.1f, 1.0f};

constexpr float GIZMO_WIDTH_PX = 2.0f;

// The marker every light shows: a ring facing the viewer with short rays
// leaving it, sized in pixels so it stays legible at any distance. This is the
// part that is always drawn and the part a click can land on.
constexpr float MARKER_RADIUS_PX = 9.0f;
constexpr float RAY_INNER_PX = 13.0f;
constexpr float RAY_OUTER_PX = 20.0f;
constexpr int MARKER_RAY_COUNT = 8;
constexpr int MARKER_CIRCLE_SEGMENTS = 32;
// A world size to fall back on when the projection is unknown, so the marker is
// still drawn rather than collapsing to a point.
constexpr float MARKER_FALLBACK_WORLD = 0.15f;

constexpr int RANGE_CIRCLE_SEGMENTS = 48;
// How far a directional light's arrow reaches, in world units.
constexpr float DIRECTION_LENGTH = 1.2f;
constexpr float DIRECTION_HEAD = 0.14f;

PhVector3f worldPos(const PhMatrix4f &m) { return {m(0, 3), m(1, 3), m(2, 3)}; }
PhVector3f worldColumn(const PhMatrix4f &m, int col) {
  return {m(0, col), m(1, col), m(2, col)};
}
PhVector3f worldAxis(const PhMatrix4f &m, int col) {
  return PhVector3f(m(0, col), m(1, col), m(2, col)).normalized();
}

// The marker's world radius for one screen pixel, or a fixed size when the
// projection is not known.
float markerScale(const PhEditorDrawContext &context,
                  const PhVector3f &origin) {
  const float perPixel = context.worldPerPixel(origin);
  return perPixel > 0.0f ? perPixel : MARKER_FALLBACK_WORLD / MARKER_RADIUS_PX;
}

// Ring plus rays, in the plane facing the camera.
void buildMarker(const PhVector3f &origin, const PhVector3f &right,
                 const PhVector3f &up, float scale, const PhColor &color,
                 PhPrimitiveBatch &batch) {
  batch.addCircle(origin, right, up, MARKER_RADIUS_PX * scale, GIZMO_WIDTH_PX,
                  color, MARKER_CIRCLE_SEGMENTS);

  for (int i = 0; i < MARKER_RAY_COUNT; ++i) {
    const float angle = i * 2.0f * std::numbers::pi_v<float> / MARKER_RAY_COUNT;
    const PhVector3f dir = right * std::cos(angle) + up * std::sin(angle);
    batch.addLine(origin + dir * (RAY_INNER_PX * scale),
                  origin + dir * (RAY_OUTER_PX * scale), GIZMO_WIDTH_PX, color);
  }
}

// An arrow along the light's forward axis, in world units.
//
// Each barb is closed back onto the shaft at its root, square to the axis, so
// the head reads as a head from any side: seen along the axis the barbs pile up
// on the shaft and only these cross-pieces are left to say where it ends.
void buildDirection(const PhVector3f &origin, const PhVector3f &forward,
                    const PhVector3f &right, const PhVector3f &up, float length,
                    const PhColor &color, PhPrimitiveBatch &batch) {
  const PhVector3f tip = origin + forward * length;
  batch.addLine(origin, tip, GIZMO_WIDTH_PX, color);

  const PhVector3f root = tip - forward * DIRECTION_HEAD;
  const PhVector3f corner[4] = {
      root + right * DIRECTION_HEAD, root + up * DIRECTION_HEAD,
      root - right * DIRECTION_HEAD, root - up * DIRECTION_HEAD};
  for (const PhVector3f &barb : corner) {
    batch.addLine(tip, barb, GIZMO_WIDTH_PX, color);
    batch.addLine(barb, root, GIZMO_WIDTH_PX, color);
  }
}

// Projects a world point into viewport pixels. False behind the camera, where
// the projection means nothing.
bool projectToScreen(const PhEditorDrawContext &context,
                     const PhVector3f &world, PhVector2f &out) {
  const auto clip = context.viewProjection *
                    PhVector4f(world.x(), world.y(), world.z(), 1.0f);
  const float w = clip(3);
  if (w <= 1e-6f)
    return false;
  out = PhVector2f((clip(0) / w * 0.5f + 0.5f) * context.viewportWidth,
                   (0.5f - clip(1) / w * 0.5f) * context.viewportHeight);
  return true;
}

// The cone a spot light covers: the circle it ends on, and the two lines that
// form its outline from where the viewer stands.
//
// Only two, not a ring of them: the silhouette is what reads as a cone. A fixed
// rosette of spokes looks like a fan from the side and clutters the view
// wherever it is not edge-on, which is why Blender draws it this way.
void buildSpotCone(const PhVector3f &origin, const PhVector3f &forward,
                   float range, float halfAngleDegrees,
                   const PhEditorDrawContext &context, const PhColor &color) {
  PhPrimitiveBatch &batch = context.batch;

  const float halfAngle = std::clamp(halfAngleDegrees, 0.0f, 89.9f) *
                          (std::numbers::pi_v<float> / 180.0f);
  const float radius = range * std::tan(halfAngle);
  const PhVector3f center = origin + forward * range;

  const PhVector3f across = (std::abs(forward.y()) < 0.99f
                                 ? forward.cross(PhVector3f(0.0f, 1.0f, 0.0f))
                                 : forward.cross(PhVector3f(1.0f, 0.0f, 0.0f)))
                                .normalized();
  const PhVector3f up = forward.cross(across).normalized();

  batch.addCircle(center, across, up, radius, GIZMO_WIDTH_PX, color,
                  RANGE_CIRCLE_SEGMENTS);

  // Which rim points the outline touches is a question about where the viewer
  // stands, so answer it there: project the rim and take the two directions
  // furthest apart as seen from the apex.
  PhVector2f apex;
  if (!projectToScreen(context, origin, apex))
    return;

  PhVector3f rimWorld[RANGE_CIRCLE_SEGMENTS];
  PhVector2f rimScreen[RANGE_CIRCLE_SEGMENTS];
  for (int i = 0; i < RANGE_CIRCLE_SEGMENTS; ++i) {
    const float angle =
        i * 2.0f * std::numbers::pi_v<float> / RANGE_CIRCLE_SEGMENTS;
    rimWorld[i] =
        center + (across * std::cos(angle) + up * std::sin(angle)) * radius;
    // Part of the rim behind the camera: there is no honest outline to draw.
    if (!projectToScreen(context, rimWorld[i], rimScreen[i]))
      return;
  }

  // Looking into the cone, the apex falls inside the rim and the cone has no
  // outline at all -- lines drawn then would cut across the circle rather than
  // bound it. The rim is convex and in order, so the apex is inside exactly
  // when every edge turns the same way about it.
  bool left = false;
  bool right = false;
  for (int i = 0; i < RANGE_CIRCLE_SEGMENTS; ++i) {
    const PhVector2f &a = rimScreen[i];
    const PhVector2f &b = rimScreen[(i + 1) % RANGE_CIRCLE_SEGMENTS];
    const float turn = (b.x() - a.x()) * (apex.y() - a.y()) -
                       (b.y() - a.y()) * (apex.x() - a.x());
    if (turn > 0.0f)
      left = true;
    else if (turn < 0.0f)
      right = true;
  }
  if (!left || !right)
    return;

  // Outside, the rim spans less than half a turn seen from the apex, so the
  // extremes about its mean direction are the two the outline touches.
  PhVector2f mean(0.0f, 0.0f);
  for (int i = 0; i < RANGE_CIRCLE_SEGMENTS; ++i) {
    const PhVector2f d = rimScreen[i] - apex;
    const float length = d.norm();
    if (length > 1e-6f)
      mean += d / length;
  }
  if (mean.norm() < 1e-6f)
    return;
  mean /= mean.norm();

  int minIndex = 0;
  int maxIndex = 0;
  float minAngle = 0.0f;
  float maxAngle = 0.0f;
  for (int i = 0; i < RANGE_CIRCLE_SEGMENTS; ++i) {
    const PhVector2f d = rimScreen[i] - apex;
    const float angle = std::atan2(mean.x() * d.y() - mean.y() * d.x(),
                                   mean.x() * d.x() + mean.y() * d.y());
    if (angle < minAngle) {
      minAngle = angle;
      minIndex = i;
    }
    if (angle > maxAngle) {
      maxAngle = angle;
      maxIndex = i;
    }
  }

  batch.addLine(origin, rimWorld[minIndex], GIZMO_WIDTH_PX, color);
  batch.addLine(origin, rimWorld[maxIndex], GIZMO_WIDTH_PX, color);
}

// The surface of a rectangle or disk.
void buildSurface(const PhVector3f &origin, const PhVector3f &across,
                  const PhVector3f &up, bool round, const PhColor &color,
                  PhPrimitiveBatch &batch) {
  const int count = round ? RANGE_CIRCLE_SEGMENTS : 4;
  const auto corner = [&](int i) -> PhVector3f {
    if (!round)
      return origin + across * (i % 4 == 0 || i % 4 == 3 ? 1.0f : -1.0f) +
             up * (i % 4 < 2 ? 1.0f : -1.0f);
    const float angle = i * 2.0f * std::numbers::pi_v<float> / count;
    return origin + across * std::cos(angle) + up * std::sin(angle);
  };
  for (int i = 0; i < count; ++i)
    batch.addLine(corner(i), corner(i + 1), GIZMO_WIDTH_PX, color);
}

// How many lumens all of its light comes to, for each candela along its middle.
float lumensPerCandela(const PhLightRenderData &light) {
  constexpr float kPi = std::numbers::pi_v<float>;
  switch (light.kind) {
  case PhLightKind::Point:
    return 4.0f * kPi;
  case PhLightKind::Spot:
    return std::max(phConeSpread(light.cosInner, light.cosOuter), 1e-6f);
  case PhLightKind::Rectangle:
  case PhLightKind::Disk:
    // Matt, so less to the sides.
    return light.twoSided ? 2.0f * kPi : kPi;
  default:
    return 1.0f;
  }
}

} // namespace

struct PhLightComponent3d::Impl {
  LightType lightType = LightType::Directional;

  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  LightUnit unit = LightUnit::Relative;
  bool useColorTemperature = false;
  float colorTemperature = 6500.0f;
  float range = 10.0f;

  // Spot light parameters
  float spotAngle = 45.0f;
  float innerSpotAngle = 30.0f;

  // Rectangle and disk parameters
  float areaWidth = 1.0f;
  float areaHeight = 1.0f;
  bool twoSided = false;
  PhRef<PhTextureResource> texture;

  // Shadows
  bool castShadows = false;
  int shadowResolution = PhShadowAtlas::MapSize;
  int shadowCascades = 1;
  float shadowDistance = 50.0f;
  float sourceRadius = 0.0f;
  float angularDiameter = 0.0f;
  float contactShadowDistance = 0.0f;
};

PhLightComponent3d::PhLightComponent3d() : _impl(std::make_unique<Impl>()) {}

PhLightComponent3d::~PhLightComponent3d() = default;

void PhLightComponent3d::setLightType(LightType type) {
  if (_impl->lightType == type) {
    return;
  }
  _impl->lightType = type;
  notifyPropertyChanged("lightType");
}

PhLightComponent3d::LightType PhLightComponent3d::lightType() const {
  return _impl->lightType;
}

void PhLightComponent3d::setColor(const PhColor &color) {
  if (_impl->color == color) {
    return;
  }
  _impl->color = color;
  notifyPropertyChanged("color");
}

PhColor PhLightComponent3d::color() const { return _impl->color; }

void PhLightComponent3d::setIntensity(float intensity) {
  if (_impl->intensity == intensity) {
    return;
  }
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

float PhLightComponent3d::intensity() const { return _impl->intensity; }

void PhLightComponent3d::setUnit(LightUnit unit) {
  if (_impl->unit == unit)
    return;
  _impl->unit = unit;
  notifyPropertyChanged("unit");
}

PhLightComponent3d::LightUnit PhLightComponent3d::unit() const {
  return _impl->unit;
}

void PhLightComponent3d::setUseColorTemperature(bool use) {
  if (_impl->useColorTemperature == use)
    return;
  _impl->useColorTemperature = use;
  notifyPropertyChanged("useColorTemperature");
}

bool PhLightComponent3d::useColorTemperature() const {
  return _impl->useColorTemperature;
}

void PhLightComponent3d::setColorTemperature(float kelvin) {
  kelvin = std::clamp(kelvin, 1667.0f, 25000.0f);
  if (_impl->colorTemperature == kelvin)
    return;
  _impl->colorTemperature = kelvin;
  notifyPropertyChanged("colorTemperature");
}

float PhLightComponent3d::colorTemperature() const {
  return _impl->colorTemperature;
}

void PhLightComponent3d::setRange(float range) {
  if (_impl->range == range) {
    return;
  }
  _impl->range = range;
  notifyPropertyChanged("range");
}

float PhLightComponent3d::range() const { return _impl->range; }

void PhLightComponent3d::setSpotAngle(float angle) {
  if (_impl->spotAngle == angle) {
    return;
  }
  _impl->spotAngle = angle;
  notifyPropertyChanged("spotAngle");
}

float PhLightComponent3d::spotAngle() const { return _impl->spotAngle; }

void PhLightComponent3d::setInnerSpotAngle(float angle) {
  if (_impl->innerSpotAngle == angle) {
    return;
  }
  _impl->innerSpotAngle = angle;
  notifyPropertyChanged("innerSpotAngle");
}

float PhLightComponent3d::innerSpotAngle() const {
  return _impl->innerSpotAngle;
}

void PhLightComponent3d::setAreaWidth(float width) {
  if (_impl->areaWidth == width) {
    return;
  }
  _impl->areaWidth = width;
  notifyPropertyChanged("areaWidth");
}

float PhLightComponent3d::areaWidth() const { return _impl->areaWidth; }

void PhLightComponent3d::setAreaHeight(float height) {
  if (_impl->areaHeight == height) {
    return;
  }
  _impl->areaHeight = height;
  notifyPropertyChanged("areaHeight");
}

float PhLightComponent3d::areaHeight() const { return _impl->areaHeight; }

void PhLightComponent3d::setTwoSided(bool twoSided) {
  if (_impl->twoSided == twoSided) {
    return;
  }
  _impl->twoSided = twoSided;
  notifyPropertyChanged("twoSided");
}

bool PhLightComponent3d::twoSided() const { return _impl->twoSided; }

void PhLightComponent3d::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

PhRef<PhTextureResource> PhLightComponent3d::texture() const {
  return _impl->texture.shared();
}

void PhLightComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

bool PhLightComponent3d::castShadows() const { return _impl->castShadows; }

void PhLightComponent3d::setShadowResolution(int pixels) {
  pixels = std::clamp(pixels, PhShadowAtlas::Unit, PhShadowAtlas::LargestMap);
  if (_impl->shadowResolution == pixels)
    return;
  _impl->shadowResolution = pixels;
  notifyPropertyChanged("shadowResolution");
}

int PhLightComponent3d::shadowResolution() const {
  return _impl->shadowResolution;
}

void PhLightComponent3d::setShadowCascades(int count) {
  count = std::clamp(count, 1, PhShadowCascades::Most);
  if (_impl->shadowCascades == count)
    return;
  _impl->shadowCascades = count;
  notifyPropertyChanged("shadowCascades");
}

int PhLightComponent3d::shadowCascades() const { return _impl->shadowCascades; }

void PhLightComponent3d::setShadowDistance(float metres) {
  metres = std::max(metres, 0.1f);
  if (_impl->shadowDistance == metres)
    return;
  _impl->shadowDistance = metres;
  notifyPropertyChanged("shadowDistance");
}

float PhLightComponent3d::shadowDistance() const {
  return _impl->shadowDistance;
}

void PhLightComponent3d::setSourceRadius(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->sourceRadius == metres)
    return;
  _impl->sourceRadius = metres;
  notifyPropertyChanged("sourceRadius");
}

float PhLightComponent3d::sourceRadius() const { return _impl->sourceRadius; }

void PhLightComponent3d::setAngularDiameter(float degrees) {
  degrees = std::clamp(degrees, 0.0f, 90.0f);
  if (_impl->angularDiameter == degrees)
    return;
  _impl->angularDiameter = degrees;
  notifyPropertyChanged("angularDiameter");
}

float PhLightComponent3d::angularDiameter() const {
  return _impl->angularDiameter;
}

void PhLightComponent3d::setContactShadowDistance(float metres) {
  metres = std::max(metres, 0.0f);
  if (_impl->contactShadowDistance == metres)
    return;
  _impl->contactShadowDistance = metres;
  notifyPropertyChanged("contactShadowDistance");
}

float PhLightComponent3d::contactShadowDistance() const {
  return _impl->contactShadowDistance;
}

bool PhLightComponent3d::getLightData(PhLightRenderData &out) const {
  if (!node() || _impl->intensity <= 0.0f)
    return false;

  const PhMatrix4f world = node()->worldMatrix();
  out.position = worldPos(world);
  // The node's forward (+Z) axis is the way the light travels, matching the
  // arrows the gizmo draws.
  out.direction = worldAxis(world, 2);
  out.color = _impl->color;
  if (_impl->useColorTemperature) {
    const PhColor glow = phColorOfTemperature(_impl->colorTemperature);
    out.color.r *= glow.r;
    out.color.g *= glow.g;
    out.color.b *= glow.b;
  }
  out.intensity = _impl->intensity;
  out.isInUnits = _impl->unit != LightUnit::Relative;

  switch (_impl->lightType) {
  case LightType::Directional:
    out.kind = PhLightKind::Directional;
    out.size = std::tan(_impl->angularDiameter * 0.5f *
                        (std::numbers::pi_v<float> / 180.0f));
    out.contact = _impl->contactShadowDistance;
    break;
  case LightType::Point:
    out.kind = PhLightKind::Point;
    out.size = _impl->sourceRadius;
    if (_impl->range <= 0.0f)
      return false;
    out.range = _impl->range;
    break;
  case LightType::Spot: {
    out.kind = PhLightKind::Spot;
    out.size = _impl->sourceRadius;
    if (_impl->range <= 0.0f)
      return false;
    out.range = _impl->range;
    // Both angles are half-angles in degrees, as the cone gizmo draws them.
    constexpr float toRad = std::numbers::pi_v<float> / 180.0f;
    const float outer = std::clamp(_impl->spotAngle, 0.0f, 89.9f);
    const float inner = std::clamp(_impl->innerSpotAngle, 0.0f, outer);
    out.cosOuter = std::cos(outer * toRad);
    out.cosInner = std::cos(inner * toRad);
    break;
  }
  case LightType::Rectangle:
  case LightType::Disk: {
    out.kind = _impl->lightType == LightType::Disk ? PhLightKind::Disk
                                                   : PhLightKind::Rectangle;
    if (_impl->range <= 0.0f)
      return false;
    out.range = _impl->range;
    out.halfAcross =
        worldColumn(world, 0) * (std::max(_impl->areaWidth, 0.0f) * 0.5f);
    out.halfUp =
        worldColumn(world, 1) * (std::max(_impl->areaHeight, 0.0f) * 0.5f);
    out.twoSided = _impl->twoSided;
    // Too narrow to have a way it faces.
    constexpr float kLeastArea = 1e-6f;
    if (!(phLightArea(out) > kLeastArea))
      return false;
    // Square to it, also where a parent's scale has leant it over.
    const PhVector3f facing = out.halfAcross.cross(out.halfUp).normalized();
    out.direction = facing.dot(out.direction) < 0.0f ? -facing : facing;
    break;
  }
  }
  if (_impl->unit == LightUnit::Lumen)
    out.intensity /= lumensPerCandela(out);
  return true;
}

void PhLightComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;

  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin = worldPos(world);
  const PhColor color = context.selected ? LIGHT_SELECTED_COLOR : LIGHT_COLOR;

  // The marker is always there: it is what says a light is here, and what a
  // click has to land on to select one.
  const float scale = markerScale(context, origin);
  buildMarker(origin, context.cameraRight, context.cameraUp, scale, color,
              context.batch);

  // What the light covers is only drawn for the selected one. A scene with
  // several lights is unreadable with every cone and range sphere in it at
  // once, and the shapes answer a question you only ask about the light you
  // are editing.
  if (!context.selected)
    return;

  const PhVector3f forward = worldAxis(world, 2);
  const PhVector3f right = worldAxis(world, 0);
  const PhVector3f up = worldAxis(world, 1);

  switch (_impl->lightType) {
  case LightType::Directional:
    buildDirection(origin, forward, right, up, DIRECTION_LENGTH, color,
                   context.batch);
    break;

  case LightType::Point:
    // One ring facing the viewer rather than three on the world axes: the
    // radius is the only thing being shown, and a single circle says it
    // without drawing a cage around the light.
    context.batch.addCircle(origin, context.cameraRight, context.cameraUp,
                            _impl->range, GIZMO_WIDTH_PX, color,
                            RANGE_CIRCLE_SEGMENTS);
    break;

  case LightType::Spot:
    buildDirection(origin, forward, right, up,
                   std::min(DIRECTION_LENGTH, _impl->range), color,
                   context.batch);
    buildSpotCone(origin, forward, _impl->range, _impl->spotAngle, context,
                  color);
    break;

  case LightType::Rectangle:
  case LightType::Disk: {
    const float length = std::min(DIRECTION_LENGTH, _impl->range);
    buildSurface(origin, worldColumn(world, 0) * (_impl->areaWidth * 0.5f),
                 worldColumn(world, 1) * (_impl->areaHeight * 0.5f),
                 _impl->lightType == LightType::Disk, color, context.batch);
    buildDirection(origin, forward, right, up, length, color, context.batch);
    if (_impl->twoSided)
      buildDirection(origin, -forward, right, up, length, color, context.batch);
    break;
  }
  }
}

float PhLightComponent3d::pick(const PhPickContext &context) const {
  // Out to the far end of the rays, so the whole marker is clickable and not
  // just its ring.
  return node()
             ? context.hitMarker(worldPos(node()->worldMatrix()), RAY_OUTER_PX)
             : -1.0f;
}

// A marquee takes it by where it stands: the node's origin, where its gizmo is
// centred.
bool PhLightComponent3d::pickRect(const PhRectPickContext &context) const {
  if (!node())
    return false;
  const PhMatrix4f world = node()->worldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

PhGpuTexture *PhLightComponent3d::cookieTexture() const {
  if (_impl->lightType != LightType::Rectangle &&
      _impl->lightType != LightType::Disk)
    return nullptr;
  auto *texture = _impl->texture.get();
  if (!texture || !texture->isGpuReady())
    return nullptr;
  return texture->gpuTexture();
}

bool PhLightComponent3d::wantsDepthMap() const { return _impl->castShadows; }

uint32_t PhLightComponent3d::depthMapCount() const {
  switch (_impl->lightType) {
  case LightType::Point:
  case LightType::Rectangle:
  case LightType::Disk:
    return PH_POINT_SHADOW_FACES;
  default:
    return 1u;
  }
}

int PhLightComponent3d::depthMapSize() const {
  return (_impl->shadowResolution + PhShadowAtlas::Unit / 2) /
         PhShadowAtlas::Unit * PhShadowAtlas::Unit;
}

int PhLightComponent3d::depthMapCascades(float &distance) const {
  distance = _impl->shadowDistance;
  return _impl->lightType == LightType::Directional && _impl->shadowCascades > 1
             ? _impl->shadowCascades
             : 0;
}

bool PhLightComponent3d::getDepthMapMatrix(const PhAABB &sceneBounds,
                                           uint32_t index,
                                           PhMatrix4f &out) const {
  PhLightRenderData data;
  if (!getLightData(data))
    return false;
  if (data.kind == PhLightKind::Point || phIsAreaLight(data.kind))
    return phPointLightViewProjection(data, index, out);
  return phLightViewProjection(data, sceneBounds, out);
}

void PhLightComponent3d::onUpdate(double deltaTime) {
  // A video goes on, a file that changed is read again.
  if (_impl->texture)
    _impl->texture->update();
}

PH_REGISTRATION {
  PhType<PhLightComponent3d>("LightComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhLightSource3d>()
      .typeMeta(PhMeta::NodePreset, "Light")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .beginEnum<PhLightComponent3d::LightType>("LightType")
      .value("Directional", PhLightComponent3d::LightType::Directional)
      .value("Point", PhLightComponent3d::LightType::Point)
      .value("Spot", PhLightComponent3d::LightType::Spot)
      .value("Rectangle", PhLightComponent3d::LightType::Rectangle)
      .value("Disk", PhLightComponent3d::LightType::Disk)
      .endEnum()
      .property("lightType", &PhLightComponent3d::lightType,
                &PhLightComponent3d::setLightType)
      // The property stays an int so scenes keep storing the number they
      // already store; the metadata is what tells the panel which enum the
      // number names.
      .property("color", &PhLightComponent3d::color,
                &PhLightComponent3d::setColor)
      .property("intensity", &PhLightComponent3d::intensity,
                &PhLightComponent3d::setIntensity)
      .beginEnum<PhLightComponent3d::LightUnit>("LightUnit")
      .value("Relative", PhLightComponent3d::LightUnit::Relative)
      .value("Lumen", PhLightComponent3d::LightUnit::Lumen)
      .value("Candela", PhLightComponent3d::LightUnit::Candela)
      .value("Lux", PhLightComponent3d::LightUnit::Lux)
      .endEnum()
      .property("unit", &PhLightComponent3d::unit, &PhLightComponent3d::setUnit)
      .meta(PhMeta::Description,
            "What the intensity counts. A Relative light is as bright in every "
            "camera. The others go by the camera's exposure and fall off as "
            "real ones do: Lumen is all the light of a lamp, Candela how "
            "strong it is where it points, Lux what falls on a surface a metre "
            "off. A directional light is always in lux, the sun about 100000")
      .property("useColorTemperature", &PhLightComponent3d::useColorTemperature,
                &PhLightComponent3d::setUseColorTemperature)
      .meta(PhMeta::Description,
            "Whether the light has the colour of its temperature, times its "
            "own colour")
      .property("colorTemperature", &PhLightComponent3d::colorTemperature,
                &PhLightComponent3d::setColorTemperature)
      .meta(PhMeta::Unit, "K")
      .meta(PhMeta::Min, 1667.0)
      .meta(PhMeta::Max, 25000.0)
      .meta(PhMeta::Step, 100.0)
      .meta(PhMeta::EditorVisibleWhen, "useColorTemperature")
      .meta(PhMeta::Description,
            "A candle has 1900, a light bulb 2700, the sun 5800, and an "
            "overcast sky 6500 or more")
      .property("range", &PhLightComponent3d::range,
                &PhLightComponent3d::setRange)
      .property("spotAngle", &PhLightComponent3d::spotAngle,
                &PhLightComponent3d::setSpotAngle)
      .meta(PhMeta::Unit, "deg")
      .property("innerSpotAngle", &PhLightComponent3d::innerSpotAngle,
                &PhLightComponent3d::setInnerSpotAngle)
      .meta(PhMeta::Unit, "deg")
      .property("areaWidth", &PhLightComponent3d::areaWidth,
                &PhLightComponent3d::setAreaWidth)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How wide a rectangle or disk light is")
      .property("areaHeight", &PhLightComponent3d::areaHeight,
                &PhLightComponent3d::setAreaHeight)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How high a rectangle or disk light is")
      .property("twoSided", &PhLightComponent3d::twoSided,
                &PhLightComponent3d::setTwoSided)
      .meta(PhMeta::Description,
            "Whether a rectangle or disk light shines from its back too")
      .property("texture", &PhLightComponent3d::texture,
                &PhLightComponent3d::setTexture)
      .meta(PhMeta::Description,
            "The picture a rectangle or disk light shines with, such as that "
            "of an LED wall")
      .property("castShadows", &PhLightComponent3d::castShadows,
                &PhLightComponent3d::setCastShadows)
      .property("shadowResolution", &PhLightComponent3d::shadowResolution,
                &PhLightComponent3d::setShadowResolution)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, static_cast<double>(PhShadowAtlas::Unit))
      .meta(PhMeta::Max, static_cast<double>(PhShadowAtlas::LargestMap))
      .meta(PhMeta::Step, static_cast<double>(PhShadowAtlas::Unit))
      .meta(PhMeta::Description,
            "How fine its shadows are. Finer ones take more memory, and a "
            "light to all sides six times as much")
      .property("shadowCascades", &PhLightComponent3d::shadowCascades,
                &PhLightComponent3d::setShadowCascades)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, static_cast<double>(PhShadowCascades::Most))
      .meta(PhMeta::Description,
            "How many maps the shadows of a directional light are parted into, "
            "finer near the camera. They are drawn anew for each camera")
      .property("shadowDistance", &PhLightComponent3d::shadowDistance,
                &PhLightComponent3d::setShadowDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Description,
            "How far from the camera there are shadows with two or more "
            "cascades")
      .property("sourceRadius", &PhLightComponent3d::sourceRadius,
                &PhLightComponent3d::setSourceRadius)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How large the bulb of a point or spot light is. A larger one has "
            "softer shadows and a larger highlight")
      .property("angularDiameter", &PhLightComponent3d::angularDiameter,
                &PhLightComponent3d::setAngularDiameter)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 90.0)
      .meta(PhMeta::Description,
            "How large a directional light looks, the sun 0.53. A larger one "
            "has softer shadows and a larger highlight")
      .property("contactShadowDistance",
                &PhLightComponent3d::contactShadowDistance,
                &PhLightComponent3d::setContactShadowDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How far towards a directional light small things in its way are "
            "looked for in the picture, for shadows where they touch what they "
            "stand on. 0 looks for none, and one light at a time has them");
}
