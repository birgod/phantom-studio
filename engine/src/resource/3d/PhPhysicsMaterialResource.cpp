#include "PhPhysicsMaterialResource.hpp"
#include "PhReflection.hpp"
#include <algorithm>

struct PhPhysicsMaterialResource::Impl {
  float friction = 0.6f;
  float restitution = 0.0f;
  float density = 1.0f;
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

PH_REGISTRATION {
  PhType<PhPhysicsMaterialResource>("PhPhysicsMaterialResource")
      .type_meta("category", "Physics")
      .constructor<>()
      .base_class<PhResource>()
      .property("friction", &PhPhysicsMaterialResource::getFriction,
                &PhPhysicsMaterialResource::setFriction)
      .property("restitution", &PhPhysicsMaterialResource::getRestitution,
                &PhPhysicsMaterialResource::setRestitution)
      .property("density", &PhPhysicsMaterialResource::getDensity,
                &PhPhysicsMaterialResource::setDensity);
}
