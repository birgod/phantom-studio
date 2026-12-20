#include "resource/3d/PhPhysicsMaterialResource.hpp"

#include "core/PhObjectMeta.hpp"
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

float PhPhysicsMaterialResource::friction() const { return _impl->friction; }

void PhPhysicsMaterialResource::setFriction(float friction) {
  friction = std::max(0.0f, friction);
  if (_impl->friction == friction)
    return;
  _impl->friction = friction;
  notifyPropertyChanged("friction");
}

int PhPhysicsMaterialResource::contactDimensions() const {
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

float PhPhysicsMaterialResource::restitution() const {
  return _impl->restitution;
}

void PhPhysicsMaterialResource::setRestitution(float restitution) {
  restitution = std::clamp(restitution, 0.0f, 1.0f);
  if (_impl->restitution == restitution)
    return;
  _impl->restitution = restitution;
  notifyPropertyChanged("restitution");
}

float PhPhysicsMaterialResource::density() const { return _impl->density; }

void PhPhysicsMaterialResource::setDensity(float density) {
  density = std::max(0.0f, density);
  if (_impl->density == density)
    return;
  _impl->density = density;
  notifyPropertyChanged("density");
}

float PhPhysicsMaterialResource::torsionalFriction() const {
  return _impl->torsionalFriction;
}

void PhPhysicsMaterialResource::setTorsionalFriction(float friction) {
  friction = std::max(0.0f, friction);
  if (_impl->torsionalFriction == friction)
    return;
  _impl->torsionalFriction = friction;
  notifyPropertyChanged("torsionalFriction");
}

float PhPhysicsMaterialResource::rollingFriction() const {
  return _impl->rollingFriction;
}

void PhPhysicsMaterialResource::setRollingFriction(float friction) {
  friction = std::max(0.0f, friction);
  if (_impl->rollingFriction == friction)
    return;
  _impl->rollingFriction = friction;
  notifyPropertyChanged("rollingFriction");
}

PhRef<PhPhysicsSettingsResource> PhPhysicsMaterialResource::settings() const {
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
      .property("friction", &PhPhysicsMaterialResource::friction,
                &PhPhysicsMaterialResource::setFriction)
      .property("contactDimensions",
                &PhPhysicsMaterialResource::contactDimensions,
                &PhPhysicsMaterialResource::setContactDimensions)
      .property("torsionalFriction",
                &PhPhysicsMaterialResource::torsionalFriction,
                &PhPhysicsMaterialResource::setTorsionalFriction)
      .property("rollingFriction", &PhPhysicsMaterialResource::rollingFriction,
                &PhPhysicsMaterialResource::setRollingFriction)
      .property("restitution", &PhPhysicsMaterialResource::restitution,
                &PhPhysicsMaterialResource::setRestitution)
      .property("density", &PhPhysicsMaterialResource::density,
                &PhPhysicsMaterialResource::setDensity)
      .property("settings", &PhPhysicsMaterialResource::settings,
                &PhPhysicsMaterialResource::setSettings)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Owned);
}
