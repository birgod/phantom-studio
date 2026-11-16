#include "resource/3d/PhPhysicsMaterialResource.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhPhysicsMaterialResource::Impl {
  float friction = 0.6f;
  int contactDimensions = 3;
  float torsionalFriction = 0.005f;
  float rollingFriction = 0.0001f;
  float restitution = 0.0f;
  float density = 1.0f;
  PhRef<PhPhysicsSettingsResource> settings;
};

PhPhysicsMaterialResource::PhPhysicsMaterialResource()
    : _impl(std::make_unique<Impl>()) {}

PhPhysicsMaterialResource::~PhPhysicsMaterialResource() = default;

float PhPhysicsMaterialResource::getFriction() const { return _impl->friction; }

void PhPhysicsMaterialResource::setFriction(float friction) {
  friction = std::max(0.0f, friction);
  if (_impl->friction == friction)
    return;
  _impl->friction = friction;
  notifyPropertyChanged("friction");
}

int PhPhysicsMaterialResource::getContactDimensions() const {
  return _impl->contactDimensions;
}

void PhPhysicsMaterialResource::setContactDimensions(int dimensions) {
  dimensions = dimensions <= 1   ? 1
               : dimensions <= 3 ? 3
               : dimensions <= 4 ? 4
                                 : 6;
  if (_impl->contactDimensions == dimensions)
    return;
  _impl->contactDimensions = dimensions;
  notifyPropertyChanged("contactDimensions");
}

float PhPhysicsMaterialResource::getRestitution() const {
  return _impl->restitution;
}

void PhPhysicsMaterialResource::setRestitution(float restitution) {
  restitution = std::clamp(restitution, 0.0f, 1.0f);
  if (_impl->restitution == restitution)
    return;
  _impl->restitution = restitution;
  notifyPropertyChanged("restitution");
}

float PhPhysicsMaterialResource::getDensity() const { return _impl->density; }

void PhPhysicsMaterialResource::setDensity(float density) {
  density = std::max(0.0f, density);
  if (_impl->density == density)
    return;
  _impl->density = density;
  notifyPropertyChanged("density");
}

float PhPhysicsMaterialResource::getTorsionalFriction() const {
  return _impl->torsionalFriction;
}

void PhPhysicsMaterialResource::setTorsionalFriction(float friction) {
  friction = std::max(0.0f, friction);
  if (_impl->torsionalFriction == friction)
    return;
  _impl->torsionalFriction = friction;
  notifyPropertyChanged("torsionalFriction");
}

float PhPhysicsMaterialResource::getRollingFriction() const {
  return _impl->rollingFriction;
}

void PhPhysicsMaterialResource::setRollingFriction(float friction) {
  friction = std::max(0.0f, friction);
  if (_impl->rollingFriction == friction)
    return;
  _impl->rollingFriction = friction;
  notifyPropertyChanged("rollingFriction");
}

PhRef<PhPhysicsSettingsResource>
PhPhysicsMaterialResource::getSettings() const {
  return _impl->settings;
}

void PhPhysicsMaterialResource::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

PH_REGISTRATION {
  PhType<PhPhysicsMaterialResource>("PhysicsMaterialResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Physics")
      .constructor<>()
      .base_class<PhResource>()
      .property("friction", &PhPhysicsMaterialResource::getFriction,
                &PhPhysicsMaterialResource::setFriction)
      .property("contactDimensions",
                &PhPhysicsMaterialResource::getContactDimensions,
                &PhPhysicsMaterialResource::setContactDimensions)
      .property("torsionalFriction",
                &PhPhysicsMaterialResource::getTorsionalFriction,
                &PhPhysicsMaterialResource::setTorsionalFriction)
      .property("rollingFriction",
                &PhPhysicsMaterialResource::getRollingFriction,
                &PhPhysicsMaterialResource::setRollingFriction)
      .property("restitution", &PhPhysicsMaterialResource::getRestitution,
                &PhPhysicsMaterialResource::setRestitution)
      .property("density", &PhPhysicsMaterialResource::getDensity,
                &PhPhysicsMaterialResource::setDensity)
      .property("settings", &PhPhysicsMaterialResource::getSettings,
                &PhPhysicsMaterialResource::setSettings)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Owned, PhVariant(true));
}
