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

float PhMujocoConstraintSettingsResource::timeConstant() const {
  return _impl->timeConstant;
}

void PhMujocoConstraintSettingsResource::setTimeConstant(float seconds) {
  if (_impl->timeConstant == seconds)
    return;
  _impl->timeConstant = seconds;
  notifyPropertyChanged("timeConstant");
}

float PhMujocoConstraintSettingsResource::dampingRatio() const {
  return _impl->dampingRatio;
}

void PhMujocoConstraintSettingsResource::setDampingRatio(float ratio) {
  if (_impl->dampingRatio == ratio)
    return;
  _impl->dampingRatio = ratio;
  notifyPropertyChanged("dampingRatio");
}

float PhMujocoConstraintSettingsResource::minImpedance() const {
  return _impl->minImpedance;
}

void PhMujocoConstraintSettingsResource::setMinImpedance(float impedance) {
  impedance = clampImpedance(impedance);
  if (_impl->minImpedance == impedance)
    return;
  _impl->minImpedance = impedance;
  notifyPropertyChanged("minImpedance");
}

float PhMujocoConstraintSettingsResource::maxImpedance() const {
  return _impl->maxImpedance;
}

void PhMujocoConstraintSettingsResource::setMaxImpedance(float impedance) {
  impedance = clampImpedance(impedance);
  if (_impl->maxImpedance == impedance)
    return;
  _impl->maxImpedance = impedance;
  notifyPropertyChanged("maxImpedance");
}

float PhMujocoConstraintSettingsResource::impedanceWidth() const {
  return _impl->impedanceWidth;
}

void PhMujocoConstraintSettingsResource::setImpedanceWidth(float width) {
  width = std::max(0.0f, width);
  if (_impl->impedanceWidth == width)
    return;
  _impl->impedanceWidth = width;
  notifyPropertyChanged("impedanceWidth");
}

float PhMujocoConstraintSettingsResource::impedanceMidpoint() const {
  return _impl->impedanceMidpoint;
}

void PhMujocoConstraintSettingsResource::setImpedanceMidpoint(float midpoint) {
  midpoint = std::max(0.0f, midpoint);
  if (_impl->impedanceMidpoint == midpoint)
    return;
  _impl->impedanceMidpoint = midpoint;
  notifyPropertyChanged("impedanceMidpoint");
}

float PhMujocoConstraintSettingsResource::impedancePower() const {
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
      .type_meta(PhMeta::Category, "Physics")
      .constructor<>()
      .base_class<PhPhysicsSettingsResource>()
      .property("timeConstant",
                &PhMujocoConstraintSettingsResource::timeConstant,
                &PhMujocoConstraintSettingsResource::setTimeConstant)
      .property("dampingRatio",
                &PhMujocoConstraintSettingsResource::dampingRatio,
                &PhMujocoConstraintSettingsResource::setDampingRatio)
      .property("minImpedance",
                &PhMujocoConstraintSettingsResource::minImpedance,
                &PhMujocoConstraintSettingsResource::setMinImpedance)
      .property("maxImpedance",
                &PhMujocoConstraintSettingsResource::maxImpedance,
                &PhMujocoConstraintSettingsResource::setMaxImpedance)
      .property("impedanceWidth",
                &PhMujocoConstraintSettingsResource::impedanceWidth,
                &PhMujocoConstraintSettingsResource::setImpedanceWidth)
      .property("impedanceMidpoint",
                &PhMujocoConstraintSettingsResource::impedanceMidpoint,
                &PhMujocoConstraintSettingsResource::setImpedanceMidpoint)
      .property("impedancePower",
                &PhMujocoConstraintSettingsResource::impedancePower,
                &PhMujocoConstraintSettingsResource::setImpedancePower);
}
