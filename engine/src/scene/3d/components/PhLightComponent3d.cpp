#include "PhLightComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhReflection.hpp"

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

void PhLightComponent3d::onUpdate(double deltaTime) {
  // Light update logic (if needed)
}

PH_REGISTRATION {
  PhType<PhLightComponent3d>("PhLightComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Light")
      .type_meta("presetCategory", "Rendering")
      .property(
          "lightType",
          [](const PhLightComponent3d &l) {
            return static_cast<int>(l.getLightType());
          },
          [](PhLightComponent3d &l, int v) {
            l.setLightType(static_cast<PhLightComponent3d::LightType>(v));
          })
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
          "castShadows",
          [](const PhLightComponent3d &l) { return l.getCastShadows(); },
          [](PhLightComponent3d &l, bool v) { l.setCastShadows(v); });
}
