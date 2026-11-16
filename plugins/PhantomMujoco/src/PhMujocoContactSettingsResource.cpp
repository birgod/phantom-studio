#include "PhMujocoContactSettingsResource.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>

struct PhMujocoContactSettingsResource::Impl {
  int contactDimensions = 3;
  float contactGap = 0.0f;
  int priority = 0;
  float solverMix = 1.0f;
  float adhesion = 0.0f;
};

PhMujocoContactSettingsResource::PhMujocoContactSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoContactSettingsResource::~PhMujocoContactSettingsResource() = default;

int PhMujocoContactSettingsResource::getContactDimensions() const {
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

float PhMujocoContactSettingsResource::getContactGap() const {
  return _impl->contactGap;
}

void PhMujocoContactSettingsResource::setContactGap(float gap) {
  gap = std::max(0.0f, gap);
  if (_impl->contactGap == gap)
    return;
  _impl->contactGap = gap;
  notifyPropertyChanged("contactGap");
}

int PhMujocoContactSettingsResource::getPriority() const {
  return _impl->priority;
}

void PhMujocoContactSettingsResource::setPriority(int priority) {
  if (_impl->priority == priority)
    return;
  _impl->priority = priority;
  notifyPropertyChanged("priority");
}

float PhMujocoContactSettingsResource::getSolverMix() const {
  return _impl->solverMix;
}

void PhMujocoContactSettingsResource::setSolverMix(float mix) {
  mix = std::max(0.0f, mix);
  if (_impl->solverMix == mix)
    return;
  _impl->solverMix = mix;
  notifyPropertyChanged("solverMix");
}

float PhMujocoContactSettingsResource::getAdhesion() const {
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
      .type_meta("category", "Physics")
      .constructor<>()
      .base_class<PhMujocoConstraintSettingsResource>()
      .property("contactDimensions",
                &PhMujocoContactSettingsResource::getContactDimensions,
                &PhMujocoContactSettingsResource::setContactDimensions)
      .property("contactGap", &PhMujocoContactSettingsResource::getContactGap,
                &PhMujocoContactSettingsResource::setContactGap)
      .property("priority", &PhMujocoContactSettingsResource::getPriority,
                &PhMujocoContactSettingsResource::setPriority)
      .property("solverMix", &PhMujocoContactSettingsResource::getSolverMix,
                &PhMujocoContactSettingsResource::setSolverMix)
      .property("adhesion", &PhMujocoContactSettingsResource::getAdhesion,
                &PhMujocoContactSettingsResource::setAdhesion);
}
