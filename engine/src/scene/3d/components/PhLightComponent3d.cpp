#include "PhLightComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhGpuPrimitiveBatch.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr float LIGHT_GIZMO_WIDTH_PX = 2.0f;
constexpr float LIGHT_SCALE_FACTOR = 0.10f;
const PhColor LIGHT_COLOR{1.0f, 0.85f, 0.2f, 1.0f};
const PhColor SPOT_COLOR{1.0f, 0.55f, 0.1f, 1.0f};

PhVector3f worldPos(const PhMatrix4f &m) { return {m(0, 3), m(1, 3), m(2, 3)}; }
PhVector3f worldAxis(const PhMatrix4f &m, int col) {
  return PhVector3f(m(0, col), m(1, col), m(2, col)).normalized();
}

void buildDirectionalGizmo(const PhMatrix4f &world, float scale,
                           PhGpuPrimitiveBatch &batch) {
  PhVector3f origin = worldPos(world);
  PhVector3f fwd = worldAxis(world, 2);
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);

  float arrowLen = scale;
  float spread = scale * 0.35f;

  // 5 parallel arrows: center + 4 at spread corners
  const PhVector3f offsets[5] = {
      {0, 0, 0},
      right * spread + up * spread,
      right * spread - up * spread,
      -right * spread + up * spread,
      -right * spread - up * spread,
  };
  for (const auto &off : offsets)
    batch.addLine(origin + off, origin + off + fwd * arrowLen,
                  LIGHT_GIZMO_WIDTH_PX, LIGHT_COLOR);

  // Small cross at center arrowhead
  PhVector3f tip = origin + fwd * arrowLen;
  float cs = scale * 0.125f;
  batch.addLine(tip - right * cs, tip + right * cs, LIGHT_GIZMO_WIDTH_PX,
                LIGHT_COLOR);
  batch.addLine(tip - up * cs, tip + up * cs, LIGHT_GIZMO_WIDTH_PX,
                LIGHT_COLOR);
}

void buildPointGizmo(const PhMatrix4f &world, float range,
                     PhGpuPrimitiveBatch &batch) {
  PhVector3f center = worldPos(world);
  PhVector3f ax0 = worldAxis(world, 0);
  PhVector3f ax1 = worldAxis(world, 1);
  PhVector3f ax2 = worldAxis(world, 2);

  batch.addCircle(center, ax0, ax1, range, LIGHT_GIZMO_WIDTH_PX, LIGHT_COLOR);
  batch.addCircle(center, ax0, ax2, range, LIGHT_GIZMO_WIDTH_PX, LIGHT_COLOR);
  batch.addCircle(center, ax1, ax2, range, LIGHT_GIZMO_WIDTH_PX, LIGHT_COLOR);
}

void buildSpotGizmo(const PhMatrix4f &world, float range, float spotAngle,
                    PhGpuPrimitiveBatch &batch) {
  PhVector3f origin = worldPos(world);
  PhVector3f fwd = worldAxis(world, 2);
  PhVector3f right = worldAxis(world, 0);
  PhVector3f up = worldAxis(world, 1);

  float halfRad = spotAngle * (std::numbers::pi_v<float> / 180.0f);
  float coneRadius = range * std::tan(halfRad);
  PhVector3f coneCenter = origin + fwd * range;

  batch.addLine(origin, coneCenter, LIGHT_GIZMO_WIDTH_PX, SPOT_COLOR);
  for (int i = 0; i < 8; i++) {
    float a = i * 2.0f * std::numbers::pi_v<float> / 8;
    PhVector3f rim = coneCenter + right * (std::cos(a) * coneRadius) +
                     up * (std::sin(a) * coneRadius);
    batch.addLine(origin, rim, LIGHT_GIZMO_WIDTH_PX, SPOT_COLOR);
  }
  batch.addCircle(coneCenter, right, up, coneRadius, LIGHT_GIZMO_WIDTH_PX,
                  SPOT_COLOR);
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

bool PhLightComponent3d::getRenderData(PhLightRenderData &out) const {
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
  const PhMatrix4f &world = getNode()->getWorldMatrix();
  switch (_impl->lightType) {
  case LightType::Spot:
    buildSpotGizmo(world, _impl->range, _impl->spotAngle, context.batch);
    break;
  case LightType::Directional: {
    float scale = std::max((context.cameraPosition - worldPos(world)).norm() *
                               LIGHT_SCALE_FACTOR,
                           0.1f);
    buildDirectionalGizmo(world, scale, context.batch);
    break;
  }
  case LightType::Point:
    buildPointGizmo(world, _impl->range, context.batch);
    break;
  }
}

void PhLightComponent3d::onUpdate(double deltaTime) {
  // Light update logic (if needed)
}

PH_REGISTRATION {
  PhType<PhLightComponent3d>("LightComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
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
      .property(
          "innerSpotAngle",
          [](const PhLightComponent3d &l) { return l.getInnerSpotAngle(); },
          [](PhLightComponent3d &l, float v) { l.setInnerSpotAngle(v); })
      .property(
          "castShadows",
          [](const PhLightComponent3d &l) { return l.getCastShadows(); },
          [](PhLightComponent3d &l, bool v) { l.setCastShadows(v); });
}
