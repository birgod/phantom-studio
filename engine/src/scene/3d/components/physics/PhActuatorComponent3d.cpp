#include "PhActuatorComponent3d.hpp"
#include "PhJointComponent3d.hpp"
#include "PhReflection.hpp"
#include "PhRigidBodyComponent3d.hpp"
#include "PhTendonComponent3d.hpp"

struct PhActuatorComponent3d::Impl {
  PhRef<PhJointComponent3d> targetJoint;
  PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
  float gear = 1.0f;
  float controlMin = 0.0f;
  float controlMax = 0.0f;
  float control = 0.0f;
  float gain = 0.0f;
  float damping = 0.0f;
  PhPhysicsMuscleDesc muscle;
  PhRef<PhTendonComponent3d> targetTendon;
  PhRef<PhRigidBodyComponent3d> targetBody;
};

PhActuatorComponent3d::PhActuatorComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhActuatorComponent3d::~PhActuatorComponent3d() = default;

PhRef<PhJointComponent3d> PhActuatorComponent3d::getTargetJoint() const {
  return _impl->targetJoint;
}

void PhActuatorComponent3d::setTargetJoint(PhRef<PhJointComponent3d> joint) {
  _impl->targetJoint = std::move(joint);
  // One transmission at a time.
  if (_impl->targetJoint.get()) {
    _impl->targetTendon = {};
    _impl->targetBody = {};
  }
  notifyPropertyChanged("targetJoint");
}

PhPhysicsActuatorType PhActuatorComponent3d::getActuatorType() const {
  return _impl->type;
}

void PhActuatorComponent3d::setActuatorType(PhPhysicsActuatorType type) {
  if (_impl->type == type)
    return;
  _impl->type = type;
  notifyPropertyChanged("actuatorType");
}

float PhActuatorComponent3d::getGear() const { return _impl->gear; }

void PhActuatorComponent3d::setGear(float gear) {
  if (_impl->gear == gear)
    return;
  _impl->gear = gear;
  notifyPropertyChanged("gear");
}

float PhActuatorComponent3d::getGain() const { return _impl->gain; }

void PhActuatorComponent3d::setGain(float gain) {
  if (_impl->gain == gain)
    return;
  _impl->gain = gain;
  notifyPropertyChanged("gain");
}

float PhActuatorComponent3d::getDamping() const { return _impl->damping; }

void PhActuatorComponent3d::setDamping(float damping) {
  if (_impl->damping == damping)
    return;
  _impl->damping = damping;
  notifyPropertyChanged("damping");
}

const PhPhysicsMuscleDesc &PhActuatorComponent3d::getMuscle() const {
  return _impl->muscle;
}

void PhActuatorComponent3d::setMuscle(PhPhysicsMuscleDesc muscle) {
  _impl->muscle = std::move(muscle);
  notifyPropertyChanged("muscle");
}

PhRef<PhRigidBodyComponent3d> PhActuatorComponent3d::getTargetBody() const {
  return _impl->targetBody;
}

void PhActuatorComponent3d::setTargetBody(PhRef<PhRigidBodyComponent3d> body) {
  if (_impl->targetBody.get() == body.get())
    return;
  _impl->targetBody = std::move(body);
  // One transmission at a time.
  if (_impl->targetBody.get()) {
    _impl->targetJoint = {};
    _impl->targetTendon = {};
  }
  notifyPropertyChanged("targetBody");
}

float PhActuatorComponent3d::getControlMin() const { return _impl->controlMin; }

void PhActuatorComponent3d::setControlMin(float value) {
  if (_impl->controlMin == value)
    return;
  _impl->controlMin = value;
  notifyPropertyChanged("controlMin");
}

float PhActuatorComponent3d::getControlMax() const { return _impl->controlMax; }

void PhActuatorComponent3d::setControlMax(float value) {
  if (_impl->controlMax == value)
    return;
  _impl->controlMax = value;
  notifyPropertyChanged("controlMax");
}

float PhActuatorComponent3d::getControl() const { return _impl->control; }

void PhActuatorComponent3d::setControl(float value) {
  if (_impl->control == value)
    return;
  _impl->control = value;
  notifyPropertyChanged("control");
}

PhRef<PhTendonComponent3d> PhActuatorComponent3d::getTargetTendon() const {
  return _impl->targetTendon;
}

void PhActuatorComponent3d::setTargetTendon(PhRef<PhTendonComponent3d> tendon) {
  if (_impl->targetTendon.get() == tendon.get())
    return;
  _impl->targetTendon = std::move(tendon);
  // One transmission at a time: driving several would be several actuators.
  if (_impl->targetTendon.get()) {
    _impl->targetJoint = {};
    _impl->targetBody = {};
  }
  notifyPropertyChanged("targetTendon");
}

PH_REGISTRATION {
  PhEnum<PhPhysicsActuatorType>("PhysicsActuatorType")
      .module("Scene3d")
      .value("Motor", PhPhysicsActuatorType::Motor)
      .value("Position", PhPhysicsActuatorType::Position)
      .value("Velocity", PhPhysicsActuatorType::Velocity)
      .value("Muscle", PhPhysicsActuatorType::Muscle);

  PhType<PhActuatorComponent3d>("ActuatorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Actuator")
      .type_meta(PhMeta::PresetCategory, "Physics")
      // Inert on a backend without it; the panel says so rather than letting it
      // look configured.
      .type_meta(PhMeta::RequiresFeature, "Actuators")
      .property("targetJoint", &PhActuatorComponent3d::getTargetJoint,
                &PhActuatorComponent3d::setTargetJoint)
      .property("targetTendon", &PhActuatorComponent3d::getTargetTendon,
                &PhActuatorComponent3d::setTargetTendon)
      .property("targetBody", &PhActuatorComponent3d::getTargetBody,
                &PhActuatorComponent3d::setTargetBody)
      .property("actuatorType", &PhActuatorComponent3d::getActuatorType,
                &PhActuatorComponent3d::setActuatorType)
      .property("gear", &PhActuatorComponent3d::getGear,
                &PhActuatorComponent3d::setGear)
      .property("gain", &PhActuatorComponent3d::getGain,
                &PhActuatorComponent3d::setGain)
      .property("damping", &PhActuatorComponent3d::getDamping,
                &PhActuatorComponent3d::setDamping)
      .property("muscle", &PhActuatorComponent3d::getMuscle,
                &PhActuatorComponent3d::setMuscle)
      .property("controlMin", &PhActuatorComponent3d::getControlMin,
                &PhActuatorComponent3d::setControlMin)
      .property("controlMax", &PhActuatorComponent3d::getControlMax,
                &PhActuatorComponent3d::setControlMax)
      .property("control", &PhActuatorComponent3d::getControl,
                &PhActuatorComponent3d::setControl);
}
