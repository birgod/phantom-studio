#include "scene/3d/components/physics/PhJointComponent3d.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

struct PhJointComponent3d::Impl {
  PhPhysicsJointType jointType = PhPhysicsJointType::Fixed;
  PhRef<PhRigidBodyComponent3d> connectedBody;
  PhVector3f anchor{0.0f, 0.0f, 0.0f};
  PhVector3f axis{0.0f, 1.0f, 0.0f};
  float lowerLimit = 0.0f;
  float upperLimit = 0.0f;
  float swingLimit = 0.0f;
  float twistLimit = 0.0f;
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
  float breakForce = 0.0f;
  float breakTorque = 0.0f;
  bool isBroken = false;
  PhRef<PhPhysicsSettingsResource> settings;
};

PhJointComponent3d::PhJointComponent3d() : _impl(std::make_unique<Impl>()) {}

PhJointComponent3d::~PhJointComponent3d() = default;

PhPhysicsJointType PhJointComponent3d::jointType() const {
  return _impl->jointType;
}

void PhJointComponent3d::setJointType(PhPhysicsJointType type) {
  if (_impl->jointType == type)
    return;
  _impl->jointType = type;
  notifyPropertyChanged("jointType");
}

PhRef<PhRigidBodyComponent3d> PhJointComponent3d::connectedBody() const {
  return _impl->connectedBody;
}

void PhJointComponent3d::setConnectedBody(PhRef<PhRigidBodyComponent3d> body) {
  _impl->connectedBody = std::move(body);
  notifyPropertyChanged("connectedBody");
}

PhVector3f PhJointComponent3d::anchor() const { return _impl->anchor; }

void PhJointComponent3d::setAnchor(const PhVector3f &anchor) {
  if (_impl->anchor == anchor)
    return;
  _impl->anchor = anchor;
  notifyPropertyChanged("anchor");
}

PhVector3f PhJointComponent3d::axis() const { return _impl->axis; }

void PhJointComponent3d::setAxis(const PhVector3f &axis) {
  if (_impl->axis == axis)
    return;
  _impl->axis = axis;
  notifyPropertyChanged("axis");
}

float PhJointComponent3d::lowerLimit() const { return _impl->lowerLimit; }

void PhJointComponent3d::setLowerLimit(float limit) {
  if (_impl->lowerLimit == limit)
    return;
  _impl->lowerLimit = limit;
  notifyPropertyChanged("lowerLimit");
}

float PhJointComponent3d::upperLimit() const { return _impl->upperLimit; }

void PhJointComponent3d::setUpperLimit(float limit) {
  if (_impl->upperLimit == limit)
    return;
  _impl->upperLimit = limit;
  notifyPropertyChanged("upperLimit");
}

float PhJointComponent3d::swingLimit() const { return _impl->swingLimit; }

void PhJointComponent3d::setSwingLimit(float limit) {
  limit = std::max(limit, 0.0f);
  if (_impl->swingLimit == limit)
    return;
  _impl->swingLimit = limit;
  notifyPropertyChanged("swingLimit");
}

float PhJointComponent3d::twistLimit() const { return _impl->twistLimit; }

void PhJointComponent3d::setTwistLimit(float limit) {
  limit = std::max(limit, 0.0f);
  if (_impl->twistLimit == limit)
    return;
  _impl->twistLimit = limit;
  notifyPropertyChanged("twistLimit");
}

bool PhJointComponent3d::isMotorEnabled() const { return _impl->motorEnabled; }

void PhJointComponent3d::setMotorEnabled(bool enabled) {
  if (_impl->motorEnabled == enabled)
    return;
  _impl->motorEnabled = enabled;
  notifyPropertyChanged("motorEnabled");
}

float PhJointComponent3d::motorTarget() const { return _impl->motorTarget; }

void PhJointComponent3d::setMotorTarget(float target) {
  if (_impl->motorTarget == target)
    return;
  _impl->motorTarget = target;
  notifyPropertyChanged("motorTarget");
}

float PhJointComponent3d::motorStrength() const { return _impl->motorStrength; }

void PhJointComponent3d::setMotorStrength(float strength) {
  strength = std::max(0.0f, strength);
  if (_impl->motorStrength == strength)
    return;
  _impl->motorStrength = strength;
  notifyPropertyChanged("motorStrength");
}

float PhJointComponent3d::damping() const { return _impl->damping; }

void PhJointComponent3d::setDamping(float value) {
  value = std::max(0.0f, value);
  if (_impl->damping == value)
    return;
  _impl->damping = value;
  notifyPropertyChanged("damping");
}

float PhJointComponent3d::stiffness() const { return _impl->stiffness; }

void PhJointComponent3d::setStiffness(float value) {
  value = std::max(0.0f, value);
  if (_impl->stiffness == value)
    return;
  _impl->stiffness = value;
  notifyPropertyChanged("stiffness");
}

float PhJointComponent3d::springReference() const {
  return _impl->springReference;
}

void PhJointComponent3d::setSpringReference(float value) {
  if (_impl->springReference == value)
    return;
  _impl->springReference = value;
  notifyPropertyChanged("springReference");
}

float PhJointComponent3d::springYield() const { return _impl->springYield; }

void PhJointComponent3d::setSpringYield(float value) {
  value = std::max(0.0f, value);
  if (_impl->springYield == value)
    return;
  _impl->springYield = value;
  notifyPropertyChanged("springYield");
}

float PhJointComponent3d::armature() const { return _impl->armature; }

void PhJointComponent3d::setArmature(float value) {
  value = std::max(0.0f, value);
  if (_impl->armature == value)
    return;
  _impl->armature = value;
  notifyPropertyChanged("armature");
}

PhRef<PhPhysicsSettingsResource> PhJointComponent3d::settings() const {
  return _impl->settings;
}

void PhJointComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

float PhJointComponent3d::frictionLoss() const { return _impl->frictionLoss; }

void PhJointComponent3d::setFrictionLoss(float value) {
  value = std::max(0.0f, value);
  if (_impl->frictionLoss == value)
    return;
  _impl->frictionLoss = value;
  notifyPropertyChanged("frictionLoss");
}

float PhJointComponent3d::initialPosition() const {
  return _impl->initialPosition;
}

void PhJointComponent3d::setInitialPosition(float position) {
  if (_impl->initialPosition == position)
    return;
  _impl->initialPosition = position;
  notifyPropertyChanged("initialPosition");
}

float PhJointComponent3d::breakForce() const { return _impl->breakForce; }

void PhJointComponent3d::setBreakForce(float force) {
  force = std::max(0.0f, force);
  if (_impl->breakForce == force)
    return;
  _impl->breakForce = force;
  notifyPropertyChanged("breakForce");
}

float PhJointComponent3d::breakTorque() const { return _impl->breakTorque; }

void PhJointComponent3d::setBreakTorque(float torque) {
  torque = std::max(0.0f, torque);
  if (_impl->breakTorque == torque)
    return;
  _impl->breakTorque = torque;
  notifyPropertyChanged("breakTorque");
}

bool PhJointComponent3d::isBroken() const { return _impl->isBroken; }

void PhJointComponent3d::setBroken(bool isBroken) {
  if (!node()) {
    _impl->isBroken = isBroken;
    return;
  }
  const auto *other = _impl->connectedBody.get();
  for (PhJointComponent3d *joint : node()->getComponents<PhJointComponent3d>())
    if (joint == this || joint->_impl->connectedBody.get() == other)
      joint->_impl->isBroken = isBroken;
}

void PhJointComponent3d::breakNow() { setBroken(true); }

void PhJointComponent3d::mend() { setBroken(false); }

void PhJointComponent3d::bear(float force, float torque) {
  const auto isOver = [](float load, float most) {
    return most > 0.0f && load > most;
  };
  if (isOver(force, _impl->breakForce) || isOver(torque, _impl->breakTorque))
    breakNow();
}

void PhJointComponent3d::onStop() {
  _impl->isBroken = false;
  PhComponent3d::onStop();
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
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Joint")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      // Inert on a backend without it; the panel says so rather than letting it
      // look configured.
      .typeMeta(PhMeta::RequiresFeature, "Joints")
      .property("damping", &PhJointComponent3d::damping,
                &PhJointComponent3d::setDamping)
      .property("stiffness", &PhJointComponent3d::stiffness,
                &PhJointComponent3d::setStiffness)
      .property("springReference", &PhJointComponent3d::springReference,
                &PhJointComponent3d::setSpringReference)
      .property("springYield", &PhJointComponent3d::springYield,
                &PhJointComponent3d::setSpringYield)
      .property("armature", &PhJointComponent3d::armature,
                &PhJointComponent3d::setArmature)
      .property("frictionLoss", &PhJointComponent3d::frictionLoss,
                &PhJointComponent3d::setFrictionLoss)
      .property("settings", &PhJointComponent3d::settings,
                &PhJointComponent3d::setSettings)
      .meta(PhMeta::NoLease)
      .property("initialPosition", &PhJointComponent3d::initialPosition,
                &PhJointComponent3d::setInitialPosition)
      .property("jointType", &PhJointComponent3d::jointType,
                &PhJointComponent3d::setJointType)
      .property("connectedBody", &PhJointComponent3d::connectedBody,
                &PhJointComponent3d::setConnectedBody)
      .property("anchor", &PhJointComponent3d::anchor,
                &PhJointComponent3d::setAnchor)
      .property("axis", &PhJointComponent3d::axis, &PhJointComponent3d::setAxis)
      .property("lowerLimit", &PhJointComponent3d::lowerLimit,
                &PhJointComponent3d::setLowerLimit)
      .property("upperLimit", &PhJointComponent3d::upperLimit,
                &PhJointComponent3d::setUpperLimit)
      .property("swingLimit", &PhJointComponent3d::swingLimit,
                &PhJointComponent3d::setSwingLimit)
      .meta(PhMeta::EditorVisibleWhen, "jointType")
      .meta(PhMeta::EditorVisibleEquals, PhPhysicsJointType::Ball)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How far its axis swings to all sides, in radians. 0 for any.")
      .property("twistLimit", &PhJointComponent3d::twistLimit,
                &PhJointComponent3d::setTwistLimit)
      .meta(PhMeta::EditorVisibleWhen, "jointType")
      .meta(PhMeta::EditorVisibleEquals, PhPhysicsJointType::Ball)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How far it turns about its axis, either way, in radians. 0 for "
            "any. Not every physics engine has it: MuJoCo does not.")
      .property("motorEnabled", &PhJointComponent3d::isMotorEnabled,
                &PhJointComponent3d::setMotorEnabled)
      .property("motorTarget", &PhJointComponent3d::motorTarget,
                &PhJointComponent3d::setMotorTarget)
      .property("motorStrength", &PhJointComponent3d::motorStrength,
                &PhJointComponent3d::setMotorStrength)
      .property("breakForce", &PhJointComponent3d::breakForce,
                &PhJointComponent3d::setBreakForce)
      .meta(PhMeta::Description,
            "How hard it can be pulled before it breaks, in newtons; what "
            "holds 1 kg up takes about 10. 0 for any. One step of a blow is "
            "many times what the same thing weighs.")
      .property("breakTorque", &PhJointComponent3d::breakTorque,
                &PhJointComponent3d::setBreakTorque)
      .meta(PhMeta::Description,
            "How hard it can be bent or wrung before it breaks, in newton "
            "metres. 0 for any.")
      .readOnlyProperty("broken", &PhJointComponent3d::isBroken)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether it is broken, until it is mended or the scene stops.")
      .method("breakNow", &PhJointComponent3d::breakNow)
      .meta(PhMeta::Description,
            "Breaks it, whatever it could take. Another joint between the same "
            "two bodies breaks with it.")
      .method("mend", &PhJointComponent3d::mend)
      .meta(PhMeta::Description, "Holds the two again, as they stand now.");
}
