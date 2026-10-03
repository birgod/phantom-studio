#include "PhMujocoContactSettingsResource.hpp"
#include <PhReflection.hpp>
#include <algorithm>

struct PhMujocoContactSettingsResource::Impl {
  float timeConstant = 0.02f;
  float dampingRatio = 1.0f;
  float minImpedance = 0.9f;
  float maxImpedance = 0.95f;
  float impedanceWidth = 0.001f;
  float impedanceMidpoint = 0.5f;
  float impedancePower = 2.0f;
  int contactDimensions = 3;
  float contactGap = 0.0f;
  int priority = 0;
  float solverMix = 1.0f;
};

PhMujocoContactSettingsResource::PhMujocoContactSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoContactSettingsResource::~PhMujocoContactSettingsResource() = default;

namespace {
// Impedance is a fraction; anything outside (0,1) makes MuJoCo reject the
// model.
float clampImpedance(float value) {
  return std::clamp(value, 0.0001f, 0.9999f);
}
} // namespace

float PhMujocoContactSettingsResource::getTimeConstant() const {
  return _impl->timeConstant;
}

void PhMujocoContactSettingsResource::setTimeConstant(float seconds) {
  if (_impl->timeConstant == seconds)
    return;
  _impl->timeConstant = seconds;
  notifyPropertyChanged("timeConstant");
}

float PhMujocoContactSettingsResource::getDampingRatio() const {
  return _impl->dampingRatio;
}

void PhMujocoContactSettingsResource::setDampingRatio(float ratio) {
  if (_impl->dampingRatio == ratio)
    return;
  _impl->dampingRatio = ratio;
  notifyPropertyChanged("dampingRatio");
}

float PhMujocoContactSettingsResource::getMinImpedance() const {
  return _impl->minImpedance;
}

void PhMujocoContactSettingsResource::setMinImpedance(float impedance) {
  impedance = clampImpedance(impedance);
  if (_impl->minImpedance == impedance)
    return;
  _impl->minImpedance = impedance;
  notifyPropertyChanged("minImpedance");
}

float PhMujocoContactSettingsResource::getMaxImpedance() const {
  return _impl->maxImpedance;
}

void PhMujocoContactSettingsResource::setMaxImpedance(float impedance) {
  impedance = clampImpedance(impedance);
  if (_impl->maxImpedance == impedance)
    return;
  _impl->maxImpedance = impedance;
  notifyPropertyChanged("maxImpedance");
}

float PhMujocoContactSettingsResource::getImpedanceWidth() const {
  return _impl->impedanceWidth;
}

void PhMujocoContactSettingsResource::setImpedanceWidth(float width) {
  width = std::max(0.0f, width);
  if (_impl->impedanceWidth == width)
    return;
  _impl->impedanceWidth = width;
  notifyPropertyChanged("impedanceWidth");
}

float PhMujocoContactSettingsResource::getImpedanceMidpoint() const {
  return _impl->impedanceMidpoint;
}

void PhMujocoContactSettingsResource::setImpedanceMidpoint(float midpoint) {
  midpoint = std::max(0.0f, midpoint);
  if (_impl->impedanceMidpoint == midpoint)
    return;
  _impl->impedanceMidpoint = midpoint;
  notifyPropertyChanged("impedanceMidpoint");
}

float PhMujocoContactSettingsResource::getImpedancePower() const {
  return _impl->impedancePower;
}

void PhMujocoContactSettingsResource::setImpedancePower(float power) {
  power = std::max(1.0f, power);
  if (_impl->impedancePower == power)
    return;
  _impl->impedancePower = power;
  notifyPropertyChanged("impedancePower");
}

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

PH_REGISTRATION {
  PhType<PhMujocoContactSettingsResource>("MujocoContactSettingsResource")
      .module("Mujoco")
      .type_meta("category", "Physics")
      .constructor<>()
      .base_class<PhPhysicsSettingsResource>()
      .property("timeConstant",
                &PhMujocoContactSettingsResource::getTimeConstant,
                &PhMujocoContactSettingsResource::setTimeConstant)
      .property("dampingRatio",
                &PhMujocoContactSettingsResource::getDampingRatio,
                &PhMujocoContactSettingsResource::setDampingRatio)
      .property("minImpedance",
                &PhMujocoContactSettingsResource::getMinImpedance,
                &PhMujocoContactSettingsResource::setMinImpedance)
      .property("maxImpedance",
                &PhMujocoContactSettingsResource::getMaxImpedance,
                &PhMujocoContactSettingsResource::setMaxImpedance)
      .property("impedanceWidth",
                &PhMujocoContactSettingsResource::getImpedanceWidth,
                &PhMujocoContactSettingsResource::setImpedanceWidth)
      .property("impedanceMidpoint",
                &PhMujocoContactSettingsResource::getImpedanceMidpoint,
                &PhMujocoContactSettingsResource::setImpedanceMidpoint)
      .property("impedancePower",
                &PhMujocoContactSettingsResource::getImpedancePower,
                &PhMujocoContactSettingsResource::setImpedancePower)
      .property("contactDimensions",
                &PhMujocoContactSettingsResource::getContactDimensions,
                &PhMujocoContactSettingsResource::setContactDimensions)
      .property("contactGap", &PhMujocoContactSettingsResource::getContactGap,
                &PhMujocoContactSettingsResource::setContactGap)
      .property("priority", &PhMujocoContactSettingsResource::getPriority,
                &PhMujocoContactSettingsResource::setPriority)
      .property("solverMix", &PhMujocoContactSettingsResource::getSolverMix,
                &PhMujocoContactSettingsResource::setSolverMix);
}
