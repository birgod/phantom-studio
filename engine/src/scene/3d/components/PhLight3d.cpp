#include "PhLight3d.hpp"
#include "PhComponent3d.hpp"
#include "PhReflection.hpp"

struct PhLight3d::Impl {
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

PhLight3d::PhLight3d() : _impl(std::make_unique<Impl>()) {}

PhLight3d::~PhLight3d() = default;

void PhLight3d::setLightType(LightType type) { _impl->lightType = type; }

PhLight3d::LightType PhLight3d::getLightType() const {
  return _impl->lightType;
}

void PhLight3d::setColor(const PhColor &color) { _impl->color = color; }

PhColor PhLight3d::getColor() const { return _impl->color; }

void PhLight3d::setIntensity(float intensity) { _impl->intensity = intensity; }

float PhLight3d::getIntensity() const { return _impl->intensity; }

void PhLight3d::setRange(float range) { _impl->range = range; }

float PhLight3d::getRange() const { return _impl->range; }

void PhLight3d::setSpotAngle(float angle) { _impl->spotAngle = angle; }

float PhLight3d::getSpotAngle() const { return _impl->spotAngle; }

void PhLight3d::setInnerSpotAngle(float angle) {
  _impl->innerSpotAngle = angle;
}

float PhLight3d::getInnerSpotAngle() const { return _impl->innerSpotAngle; }

void PhLight3d::setCastShadows(bool castShadows) {
  _impl->castShadows = castShadows;
}

bool PhLight3d::getCastShadows() const { return _impl->castShadows; }

void PhLight3d::onUpdate(double deltaTime) {
  // Light update logic (if needed)
}

PH_REGISTRATION {
  PhType<PhLight3d>("PhLight3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("lightType",
                [](const PhLight3d &l) {
                  return static_cast<int>(l.getLightType());
                },
                [](PhLight3d &l, int v) {
                  l.setLightType(static_cast<PhLight3d::LightType>(v));
                })
      .property("color",
                [](const PhLight3d &l) { return l.getColor(); },
                [](PhLight3d &l, const PhColor &v) { l.setColor(v); })
      .property("intensity",
                [](const PhLight3d &l) { return l.getIntensity(); },
                [](PhLight3d &l, float v) { l.setIntensity(v); })
      .property("range",
                [](const PhLight3d &l) { return l.getRange(); },
                [](PhLight3d &l, float v) { l.setRange(v); })
      .property("spotAngle",
                [](const PhLight3d &l) { return l.getSpotAngle(); },
                [](PhLight3d &l, float v) { l.setSpotAngle(v); })
      .property("castShadows",
                [](const PhLight3d &l) { return l.getCastShadows(); },
                [](PhLight3d &l, bool v) { l.setCastShadows(v); });
}
