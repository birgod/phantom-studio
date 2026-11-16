#include "scene/3d/components/PhLightComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"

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

} // namespace

struct PhLightComponent3d::Impl {
  LightType lightType = LightType::Directional;

  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  float range = 10.0f;

  // Spot light parameters
  float spotAngle = 45.0f;
  float innerSpotAngle = 30.0f;

  // Shadows
  bool castShadows = false;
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

PhLightComponent3d::LightType PhLightComponent3d::getLightType() const {
  return _impl->lightType;
}

void PhLightComponent3d::setColor(const PhColor &color) {
  if (_impl->color == color) {
    return;
  }
  _impl->color = color;
  notifyPropertyChanged("color");
}

PhColor PhLightComponent3d::getColor() const { return _impl->color; }

void PhLightComponent3d::setIntensity(float intensity) {
  if (_impl->intensity == intensity) {
    return;
  }
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

float PhLightComponent3d::getIntensity() const { return _impl->intensity; }

void PhLightComponent3d::setRange(float range) {
  if (_impl->range == range) {
    return;
  }
  _impl->range = range;
  notifyPropertyChanged("range");
}

float PhLightComponent3d::getRange() const { return _impl->range; }

void PhLightComponent3d::setSpotAngle(float angle) {
  if (_impl->spotAngle == angle) {
    return;
  }
  _impl->spotAngle = angle;
  notifyPropertyChanged("spotAngle");
}

float PhLightComponent3d::getSpotAngle() const { return _impl->spotAngle; }

void PhLightComponent3d::setInnerSpotAngle(float angle) {
  if (_impl->innerSpotAngle == angle) {
    return;
  }
  _impl->innerSpotAngle = angle;
  notifyPropertyChanged("innerSpotAngle");
}

float PhLightComponent3d::getInnerSpotAngle() const {
  return _impl->innerSpotAngle;
}

void PhLightComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

bool PhLightComponent3d::getCastShadows() const { return _impl->castShadows; }

bool PhLightComponent3d::getLightData(PhLightRenderData &out) const {
  if (!getNode() || _impl->intensity <= 0.0f)
    return false;

  const PhMatrix4f world = getNode()->getWorldMatrix();
  out.position = worldPos(world);
  // The node's forward (+Z) axis is the way the light travels, matching the
  // arrows the gizmo draws.
  out.direction = worldAxis(world, 2);
  out.color = _impl->color;
  out.intensity = _impl->intensity;

  switch (_impl->lightType) {
  case LightType::Directional:
    out.kind = PhLightKind::Directional;
    break;
  case LightType::Point:
    out.kind = PhLightKind::Point;
    if (_impl->range <= 0.0f)
      return false;
    out.range = _impl->range;
    break;
  case LightType::Spot: {
    out.kind = PhLightKind::Spot;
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
  }
  return true;
}

void PhLightComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!getNode())
    return;

  const PhMatrix4f world = getNode()->getWorldMatrix();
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
  }
}

float PhLightComponent3d::pick(const PhPickContext &context) const {
  if (!getNode())
    return -1.0f;

  const PhVector3f origin = worldPos(getNode()->getWorldMatrix());

  // The marker is drawn at a fixed pixel size, so it is picked at one too:
  // project its centre and measure the cursor against it in screen space. A
  // world-space test would shrink with distance exactly where the marker does
  // not.
  const auto clip = context.viewProjection *
                    PhVector4f(origin.x(), origin.y(), origin.z(), 1.0f);
  const float w = clip(3);
  if (w <= 0.0f)
    return -1.0f;

  const PhVector2f screen((clip(0) / w * 0.5f + 0.5f) * context.viewportWidth,
                          (0.5f - clip(1) / w * 0.5f) * context.viewportHeight);

  // Out to the far end of the rays, so the whole marker is clickable and not
  // just its ring.
  if ((context.cursor - screen).norm() > RAY_OUTER_PX)
    return -1.0f;

  const float t = (origin - context.rayOrigin).dot(context.rayDirection);
  return t > 0.0f ? t : -1.0f;
}

// A marquee takes it by where it stands: the node's origin, where its gizmo is
// centred.
bool PhLightComponent3d::pickRect(const PhRectPickContext &context) const {
  if (!getNode())
    return false;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  return context.containsPoint(
      PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
}

bool PhLightComponent3d::wantsDepthMap() const { return _impl->castShadows; }

uint32_t PhLightComponent3d::depthMapCount() const {
  return _impl->lightType == LightType::Point ? PH_POINT_SHADOW_FACES : 1u;
}

bool PhLightComponent3d::getDepthMapMatrix(const PhAABB &sceneBounds,
                                           uint32_t index,
                                           PhMatrix4f &out) const {
  PhLightRenderData data;
  if (!getLightData(data))
    return false;
  if (data.kind == PhLightKind::Point)
    return phPointLightViewProjection(data, index, out);
  return phLightViewProjection(data, sceneBounds, out);
}

void PhLightComponent3d::onUpdate(double deltaTime) {
  // Light update logic (if needed)
}

PH_REGISTRATION {
  PhType<PhLightComponent3d>("LightComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhLightSource3d>()
      .type_meta(PhMeta::NodePreset, "Light")
      .type_meta(PhMeta::PresetCategory, "Rendering")
      .begin_enum<PhLightComponent3d::LightType>("LightType")
      .value("Directional", PhLightComponent3d::LightType::Directional)
      .value("Point", PhLightComponent3d::LightType::Point)
      .value("Spot", PhLightComponent3d::LightType::Spot)
      .end_enum()
      .property(
          "lightType",
          [](const PhLightComponent3d &l) {
            return static_cast<int>(l.getLightType());
          },
          [](PhLightComponent3d &l, int v) {
            l.setLightType(static_cast<PhLightComponent3d::LightType>(v));
          })
      // The property stays an int so scenes keep storing the number they
      // already store; the metadata is what tells the panel which enum the
      // number names.
      .meta(PhMeta::Enum, "LightType")
      .property(
          "color", [](const PhLightComponent3d &l) { return l.getColor(); },
          [](PhLightComponent3d &l, const PhColor &v) { l.setColor(v); })
      .property(
          "intensity",
          [](const PhLightComponent3d &l) { return l.getIntensity(); },
          [](PhLightComponent3d &l, float v) { l.setIntensity(v); })
      .property(
          "range", [](const PhLightComponent3d &l) { return l.getRange(); },
          [](PhLightComponent3d &l, float v) { l.setRange(v); })
      .property(
          "spotAngle",
          [](const PhLightComponent3d &l) { return l.getSpotAngle(); },
          [](PhLightComponent3d &l, float v) { l.setSpotAngle(v); })
      .meta(PhMeta::Unit, "deg")
      .property(
          "innerSpotAngle",
          [](const PhLightComponent3d &l) { return l.getInnerSpotAngle(); },
          [](PhLightComponent3d &l, float v) { l.setInnerSpotAngle(v); })
      .meta(PhMeta::Unit, "deg")
      .property(
          "castShadows",
          [](const PhLightComponent3d &l) { return l.getCastShadows(); },
          [](PhLightComponent3d &l, bool v) { l.setCastShadows(v); });
}
