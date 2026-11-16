#include "scene/3d/components/physics/PhJointComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"

#include <algorithm>

struct PhJointComponent3d::Impl {
  PhPhysicsJointType jointType = PhPhysicsJointType::Fixed;
  PhRef<PhRigidBodyComponent3d> connectedBody;
  PhVector3f anchor{0.0f, 0.0f, 0.0f};
  PhVector3f axis{0.0f, 1.0f, 0.0f};
  float lowerLimit = 0.0f;
  float upperLimit = 0.0f;
  bool motorEnabled = false;
  float motorTarget = 0.0f;
  float motorStrength = 0.0f;
  float damping = 0.0f;
  float stiffness = 0.0f;
  float springReference = 0.0f;
  float springYield = 0.0f;
  float armature = 0.0f;
  float frictionLoss = 0.0f;
  float initialPosition = 0.0f;
  PhRef<PhPhysicsSettingsResource> settings;
};

PhJointComponent3d::PhJointComponent3d() : _impl(std::make_unique<Impl>()) {}

PhJointComponent3d::~PhJointComponent3d() = default;

PhPhysicsJointType PhJointComponent3d::getJointType() const {
  return _impl->jointType;
}

void PhJointComponent3d::setJointType(PhPhysicsJointType type) {
  if (_impl->jointType == type)
    return;
  _impl->jointType = type;
  notifyPropertyChanged("jointType");
}

PhRef<PhRigidBodyComponent3d> PhJointComponent3d::getConnectedBody() const {
  return _impl->connectedBody;
}

void PhJointComponent3d::setConnectedBody(PhRef<PhRigidBodyComponent3d> body) {
  _impl->connectedBody = std::move(body);
  notifyPropertyChanged("connectedBody");
}

PhVector3f PhJointComponent3d::getAnchor() const { return _impl->anchor; }

void PhJointComponent3d::setAnchor(const PhVector3f &anchor) {
  if (_impl->anchor == anchor)
    return;
  _impl->anchor = anchor;
  notifyPropertyChanged("anchor");
}

PhVector3f PhJointComponent3d::getAxis() const { return _impl->axis; }

void PhJointComponent3d::setAxis(const PhVector3f &axis) {
  if (_impl->axis == axis)
    return;
  _impl->axis = axis;
  notifyPropertyChanged("axis");
}

float PhJointComponent3d::getLowerLimit() const { return _impl->lowerLimit; }

void PhJointComponent3d::setLowerLimit(float limit) {
  if (_impl->lowerLimit == limit)
    return;
  _impl->lowerLimit = limit;
  notifyPropertyChanged("lowerLimit");
}

float PhJointComponent3d::getUpperLimit() const { return _impl->upperLimit; }

void PhJointComponent3d::setUpperLimit(float limit) {
  if (_impl->upperLimit == limit)
    return;
  _impl->upperLimit = limit;
  notifyPropertyChanged("upperLimit");
}

bool PhJointComponent3d::isMotorEnabled() const { return _impl->motorEnabled; }

void PhJointComponent3d::setMotorEnabled(bool enabled) {
  if (_impl->motorEnabled == enabled)
    return;
  _impl->motorEnabled = enabled;
  notifyPropertyChanged("motorEnabled");
}

float PhJointComponent3d::getMotorTarget() const { return _impl->motorTarget; }

void PhJointComponent3d::setMotorTarget(float target) {
  if (_impl->motorTarget == target)
    return;
  _impl->motorTarget = target;
  notifyPropertyChanged("motorTarget");
}

float PhJointComponent3d::getMotorStrength() const {
  return _impl->motorStrength;
}

void PhJointComponent3d::setMotorStrength(float strength) {
  strength = std::max(0.0f, strength);
  if (_impl->motorStrength == strength)
    return;
  _impl->motorStrength = strength;
  notifyPropertyChanged("motorStrength");
}

float PhJointComponent3d::getDamping() const { return _impl->damping; }

void PhJointComponent3d::setDamping(float value) {
  value = std::max(0.0f, value);
  if (_impl->damping == value)
    return;
  _impl->damping = value;
  notifyPropertyChanged("damping");
}

float PhJointComponent3d::getStiffness() const { return _impl->stiffness; }

void PhJointComponent3d::setStiffness(float value) {
  value = std::max(0.0f, value);
  if (_impl->stiffness == value)
    return;
  _impl->stiffness = value;
  notifyPropertyChanged("stiffness");
}

float PhJointComponent3d::getSpringReference() const {
  return _impl->springReference;
}

void PhJointComponent3d::setSpringReference(float value) {
  if (_impl->springReference == value)
    return;
  _impl->springReference = value;
  notifyPropertyChanged("springReference");
}

float PhJointComponent3d::getSpringYield() const { return _impl->springYield; }

void PhJointComponent3d::setSpringYield(float value) {
  value = std::max(0.0f, value);
  if (_impl->springYield == value)
    return;
  _impl->springYield = value;
  notifyPropertyChanged("springYield");
}

float PhJointComponent3d::getArmature() const { return _impl->armature; }

void PhJointComponent3d::setArmature(float value) {
  value = std::max(0.0f, value);
  if (_impl->armature == value)
    return;
  _impl->armature = value;
  notifyPropertyChanged("armature");
}

PhRef<PhPhysicsSettingsResource> PhJointComponent3d::getSettings() const {
  return _impl->settings;
}

void PhJointComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

float PhJointComponent3d::getFrictionLoss() const {
  return _impl->frictionLoss;
}

void PhJointComponent3d::setFrictionLoss(float value) {
  value = std::max(0.0f, value);
  if (_impl->frictionLoss == value)
    return;
  _impl->frictionLoss = value;
  notifyPropertyChanged("frictionLoss");
}

float PhJointComponent3d::getInitialPosition() const {
  return _impl->initialPosition;
}

void PhJointComponent3d::setInitialPosition(float position) {
  if (_impl->initialPosition == position)
    return;
  _impl->initialPosition = position;
  notifyPropertyChanged("initialPosition");
}

PH_REGISTRATION {
  PhEnum<PhPhysicsJointType>("PhysicsJointType")
      .module("Scene3d")
      .value("Fixed", PhPhysicsJointType::Fixed)
      .value("Hinge", PhPhysicsJointType::Hinge)
      .value("Slider", PhPhysicsJointType::Slider)
      .value("Ball", PhPhysicsJointType::Ball)
      .value("Generic6Dof", PhPhysicsJointType::Generic6Dof);

  PhType<PhJointComponent3d>("JointComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Joint")
      .type_meta(PhMeta::PresetCategory, "Physics")
      // Inert on a backend without it; the panel says so rather than letting it
      // look configured.
      .type_meta(PhMeta::RequiresFeature, "Joints")
      .property("damping", &PhJointComponent3d::getDamping,
                &PhJointComponent3d::setDamping)
      .property("stiffness", &PhJointComponent3d::getStiffness,
                &PhJointComponent3d::setStiffness)
      .property("springReference", &PhJointComponent3d::getSpringReference,
                &PhJointComponent3d::setSpringReference)
      .property("springYield", &PhJointComponent3d::getSpringYield,
                &PhJointComponent3d::setSpringYield)
      .property("armature", &PhJointComponent3d::getArmature,
                &PhJointComponent3d::setArmature)
      .property("frictionLoss", &PhJointComponent3d::getFrictionLoss,
                &PhJointComponent3d::setFrictionLoss)
      .property("settings", &PhJointComponent3d::getSettings,
                &PhJointComponent3d::setSettings)
      .meta(PhMeta::NoClaim, true)
      .property("initialPosition", &PhJointComponent3d::getInitialPosition,
                &PhJointComponent3d::setInitialPosition)
      .property("jointType", &PhJointComponent3d::getJointType,
                &PhJointComponent3d::setJointType)
      .property("connectedBody", &PhJointComponent3d::getConnectedBody,
                &PhJointComponent3d::setConnectedBody)
      .property("anchor", &PhJointComponent3d::getAnchor,
                &PhJointComponent3d::setAnchor)
      .property("axis", &PhJointComponent3d::getAxis,
                &PhJointComponent3d::setAxis)
      .property("lowerLimit", &PhJointComponent3d::getLowerLimit,
                &PhJointComponent3d::setLowerLimit)
      .property("upperLimit", &PhJointComponent3d::getUpperLimit,
                &PhJointComponent3d::setUpperLimit)
      .property("motorEnabled", &PhJointComponent3d::isMotorEnabled,
                &PhJointComponent3d::setMotorEnabled)
      .property("motorTarget", &PhJointComponent3d::getMotorTarget,
                &PhJointComponent3d::setMotorTarget)
      .property("motorStrength", &PhJointComponent3d::getMotorStrength,
                &PhJointComponent3d::setMotorStrength);
}
