#include "PhMujocoContactSettingsResource.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>

struct PhMujocoContactSettingsResource::Impl {
  int contactDimensions = 3;
  float contactGap = 0.0f;
  int priority = 0;
  float adhesion = 0.0f;
};

PhMujocoContactSettingsResource::PhMujocoContactSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoContactSettingsResource::~PhMujocoContactSettingsResource() = default;

int PhMujocoContactSettingsResource::contactDimensions() const {
  return _impl->contactDimensions;
}

void PhMujocoContactSettingsResource::setContactDimensions(int dimensions) {
  // MuJoCo accepts only these; anything else makes the model invalid.
  static constexpr int kAllowed[] = {1, 3, 4, 6};
  if (std::find(std::begin(kAllowed), std::end(kAllowed), dimensions) ==
      std::end(kAllowed))
    return;
  if (_impl->contactDimensions == dimensions)
    return;
  _impl->contactDimensions = dimensions;
  notifyPropertyChanged("contactDimensions");
}

float PhMujocoContactSettingsResource::contactGap() const {
  return _impl->contactGap;
}

void PhMujocoContactSettingsResource::setContactGap(float gap) {
  gap = std::max(0.0f, gap);
  if (_impl->contactGap == gap)
    return;
  _impl->contactGap = gap;
  notifyPropertyChanged("contactGap");
}

int PhMujocoContactSettingsResource::priority() const {
  return _impl->priority;
}

void PhMujocoContactSettingsResource::setPriority(int priority) {
  if (_impl->priority == priority)
    return;
  _impl->priority = priority;
  notifyPropertyChanged("priority");
}

float PhMujocoContactSettingsResource::adhesion() const {
  return _impl->adhesion;
}

void PhMujocoContactSettingsResource::setAdhesion(float force) {
  force = std::max(0.0f, force);
  if (_impl->adhesion == force)
    return;
  _impl->adhesion = force;
  notifyPropertyChanged("adhesion");
}

PH_REGISTRATION {
  PhType<PhMujocoContactSettingsResource>("MujocoContactSettingsResource")
      .module("Mujoco")
      .type_meta(PhMeta::Category, "Physics")
      .constructor<>()
      .base_class<PhMujocoConstraintSettingsResource>()
      .property("contactDimensions",
                &PhMujocoContactSettingsResource::contactDimensions,
                &PhMujocoContactSettingsResource::setContactDimensions)
      .property("contactGap", &PhMujocoContactSettingsResource::contactGap,
                &PhMujocoContactSettingsResource::setContactGap)
      .property("priority", &PhMujocoContactSettingsResource::priority,
                &PhMujocoContactSettingsResource::setPriority)
      .property("adhesion", &PhMujocoContactSettingsResource::adhesion,
                &PhMujocoContactSettingsResource::setAdhesion);
}
