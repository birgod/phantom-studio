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

void PhLight3d::setLightType(LightType type) {
  if (_impl->lightType == type) {
    return;
  }
  _impl->lightType = type;
  notifyChanged("lightType");
}

PhLight3d::LightType PhLight3d::getLightType() const {
  return _impl->lightType;
}

void PhLight3d::setColor(const PhColor &color) {
  if (_impl->color == color) {
    return;
  }
  _impl->color = color;
  notifyChanged("color");
}

PhColor PhLight3d::getColor() const { return _impl->color; }

void PhLight3d::setIntensity(float intensity) {
  if (_impl->intensity == intensity) {
    return;
  }
  _impl->intensity = intensity;
  notifyChanged("intensity");
}

float PhLight3d::getIntensity() const { return _impl->intensity; }

void PhLight3d::setRange(float range) {
  if (_impl->range == range) {
    return;
  }
  _impl->range = range;
  notifyChanged("range");
}

float PhLight3d::getRange() const { return _impl->range; }

void PhLight3d::setSpotAngle(float angle) {
  if (_impl->spotAngle == angle) {
    return;
  }
  _impl->spotAngle = angle;
  notifyChanged("spotAngle");
}

float PhLight3d::getSpotAngle() const { return _impl->spotAngle; }

void PhLight3d::setInnerSpotAngle(float angle) {
  if (_impl->innerSpotAngle == angle) {
    return;
  }
  _impl->innerSpotAngle = angle;
  notifyChanged("innerSpotAngle");
}

float PhLight3d::getInnerSpotAngle() const { return _impl->innerSpotAngle; }

void PhLight3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyChanged("castShadows");
}

bool PhLight3d::getCastShadows() const { return _impl->castShadows; }

void PhLight3d::onUpdate(double deltaTime) {
  // Light update logic (if needed)
}

PH_REGISTRATION {
  PhType<PhLight3d>("PhLight3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property(
          "lightType",
          [](const PhLight3d &l) { return static_cast<int>(l.getLightType()); },
          [](PhLight3d &l, int v) {
            l.setLightType(static_cast<PhLight3d::LightType>(v));
          })
      .property(
          "color", [](const PhLight3d &l) { return l.getColor(); },
          [](PhLight3d &l, const PhColor &v) { l.setColor(v); })
      .property(
          "intensity", [](const PhLight3d &l) { return l.getIntensity(); },
          [](PhLight3d &l, float v) { l.setIntensity(v); })
      .property(
          "range", [](const PhLight3d &l) { return l.getRange(); },
          [](PhLight3d &l, float v) { l.setRange(v); })
      .property(
          "spotAngle", [](const PhLight3d &l) { return l.getSpotAngle(); },
          [](PhLight3d &l, float v) { l.setSpotAngle(v); })
      .property(
          "castShadows", [](const PhLight3d &l) { return l.getCastShadows(); },
          [](PhLight3d &l, bool v) { l.setCastShadows(v); });
}
