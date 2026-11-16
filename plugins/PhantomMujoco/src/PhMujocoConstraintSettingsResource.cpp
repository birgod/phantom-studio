#include "PhMujocoConstraintSettingsResource.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>

struct PhMujocoConstraintSettingsResource::Impl {
  float timeConstant = 0.02f;
  float dampingRatio = 1.0f;
  float minImpedance = 0.9f;
  float maxImpedance = 0.95f;
  float impedanceWidth = 0.001f;
  float impedanceMidpoint = 0.5f;
  float impedancePower = 2.0f;
};

PhMujocoConstraintSettingsResource::PhMujocoConstraintSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoConstraintSettingsResource::~PhMujocoConstraintSettingsResource() =
    default;

namespace {
// Impedance is a fraction; anything outside (0,1) makes MuJoCo reject the
// model.
float clampImpedance(float value) {
  return std::clamp(value, 0.0001f, 0.9999f);
}
} // namespace

float PhMujocoConstraintSettingsResource::getTimeConstant() const {
  return _impl->timeConstant;
}

void PhMujocoConstraintSettingsResource::setTimeConstant(float seconds) {
  if (_impl->timeConstant == seconds)
    return;
  _impl->timeConstant = seconds;
  notifyPropertyChanged("timeConstant");
}

float PhMujocoConstraintSettingsResource::getDampingRatio() const {
  return _impl->dampingRatio;
}

void PhMujocoConstraintSettingsResource::setDampingRatio(float ratio) {
  if (_impl->dampingRatio == ratio)
    return;
  _impl->dampingRatio = ratio;
  notifyPropertyChanged("dampingRatio");
}

float PhMujocoConstraintSettingsResource::getMinImpedance() const {
  return _impl->minImpedance;
}

void PhMujocoConstraintSettingsResource::setMinImpedance(float impedance) {
  impedance = clampImpedance(impedance);
  if (_impl->minImpedance == impedance)
    return;
  _impl->minImpedance = impedance;
  notifyPropertyChanged("minImpedance");
}

float PhMujocoConstraintSettingsResource::getMaxImpedance() const {
  return _impl->maxImpedance;
}

void PhMujocoConstraintSettingsResource::setMaxImpedance(float impedance) {
  impedance = clampImpedance(impedance);
  if (_impl->maxImpedance == impedance)
    return;
  _impl->maxImpedance = impedance;
  notifyPropertyChanged("maxImpedance");
}

float PhMujocoConstraintSettingsResource::getImpedanceWidth() const {
  return _impl->impedanceWidth;
}

void PhMujocoConstraintSettingsResource::setImpedanceWidth(float width) {
  width = std::max(0.0f, width);
  if (_impl->impedanceWidth == width)
    return;
  _impl->impedanceWidth = width;
  notifyPropertyChanged("impedanceWidth");
}

float PhMujocoConstraintSettingsResource::getImpedanceMidpoint() const {
  return _impl->impedanceMidpoint;
}

void PhMujocoConstraintSettingsResource::setImpedanceMidpoint(float midpoint) {
  midpoint = std::max(0.0f, midpoint);
  if (_impl->impedanceMidpoint == midpoint)
    return;
  _impl->impedanceMidpoint = midpoint;
  notifyPropertyChanged("impedanceMidpoint");
}

float PhMujocoConstraintSettingsResource::getImpedancePower() const {
  return _impl->impedancePower;
}

void PhMujocoConstraintSettingsResource::setImpedancePower(float power) {
  power = std::max(1.0f, power);
  if (_impl->impedancePower == power)
    return;
  _impl->impedancePower = power;
  notifyPropertyChanged("impedancePower");
}

PH_REGISTRATION {
  PhType<PhMujocoConstraintSettingsResource>("MujocoConstraintSettingsResource")
      .module("Mujoco")
      .type_meta("category", "Physics")
      .constructor<>()
      .base_class<PhPhysicsSettingsResource>()
      .property("timeConstant",
                &PhMujocoConstraintSettingsResource::getTimeConstant,
                &PhMujocoConstraintSettingsResource::setTimeConstant)
      .property("dampingRatio",
                &PhMujocoConstraintSettingsResource::getDampingRatio,
                &PhMujocoConstraintSettingsResource::setDampingRatio)
      .property("minImpedance",
                &PhMujocoConstraintSettingsResource::getMinImpedance,
                &PhMujocoConstraintSettingsResource::setMinImpedance)
      .property("maxImpedance",
                &PhMujocoConstraintSettingsResource::getMaxImpedance,
                &PhMujocoConstraintSettingsResource::setMaxImpedance)
      .property("impedanceWidth",
                &PhMujocoConstraintSettingsResource::getImpedanceWidth,
                &PhMujocoConstraintSettingsResource::setImpedanceWidth)
      .property("impedanceMidpoint",
                &PhMujocoConstraintSettingsResource::getImpedanceMidpoint,
                &PhMujocoConstraintSettingsResource::setImpedanceMidpoint)
      .property("impedancePower",
                &PhMujocoConstraintSettingsResource::getImpedancePower,
                &PhMujocoConstraintSettingsResource::setImpedancePower);
}
