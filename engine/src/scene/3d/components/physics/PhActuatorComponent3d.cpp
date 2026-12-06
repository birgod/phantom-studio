#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"

#include "core/PhObjectRegistry.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhDeformableComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/3d/components/physics/PhTendonComponent3d.hpp"

#include <algorithm>

struct PhActuatorComponent3d::Impl {
  PhRef<PhJointComponent3d> targetJoint;
  PhPhysicsActuatorType type = PhPhysicsActuatorType::Motor;
  float gear = 1.0f;
  float controlMin = 0.0f;
  float forceMin = 0.0f;
  float forceMax = 0.0f;
  float noLoadSpeed = 0.0f;
  PhVector3f forceGear{0.0f, 0.0f, 0.0f};
  PhVector3f torqueGear{0.0f, 0.0f, 0.0f};
  PhRef<PhPhysicsSettingsResource> settings;
  float controlMax = 0.0f;
  float control = 0.0f;
  float gain = 0.0f;
  float damping = 0.0f;
  float bias = 0.0f;
  PhPhysicsMuscleDesc muscle;
  PhRef<PhTendonComponent3d> targetTendon;
  PhRef<PhRigidBodyComponent3d> targetBody;
  PhRef<PhDeformableComponent3d> targetDeformable;
  int twistEdge = 0;
  PhPhysicsSliderCrankDesc sliderCrank;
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
    _impl->targetDeformable = {};
    _impl->sliderCrank = {};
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

float PhActuatorComponent3d::getBias() const { return _impl->bias; }

void PhActuatorComponent3d::setBias(float bias) {
  if (_impl->bias == bias)
    return;
  _impl->bias = bias;
  notifyPropertyChanged("bias");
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
    _impl->targetDeformable = {};
    _impl->sliderCrank = {};
  }
  notifyPropertyChanged("targetBody");
}

PhRef<PhDeformableComponent3d>
PhActuatorComponent3d::getTargetDeformable() const {
  return _impl->targetDeformable;
}

void PhActuatorComponent3d::setTargetDeformable(
    PhRef<PhDeformableComponent3d> deformable) {
  if (_impl->targetDeformable.get() == deformable.get())
    return;
  _impl->targetDeformable = std::move(deformable);
  // One transmission at a time.
  if (_impl->targetDeformable.get()) {
    _impl->targetJoint = {};
    _impl->targetTendon = {};
    _impl->targetBody = {};
    _impl->sliderCrank = {};
  }
  notifyPropertyChanged("targetDeformable");
}

int PhActuatorComponent3d::getTwistEdge() const { return _impl->twistEdge; }

void PhActuatorComponent3d::setTwistEdge(int edge) {
  edge = std::max(0, edge);
  if (_impl->twistEdge == edge)
    return;
  _impl->twistEdge = edge;
  notifyPropertyChanged("twistEdge");
}

float PhActuatorComponent3d::getForceMin() const { return _impl->forceMin; }

void PhActuatorComponent3d::setForceMin(float value) {
  if (_impl->forceMin == value)
    return;
  _impl->forceMin = value;
  notifyPropertyChanged("forceMin");
}

float PhActuatorComponent3d::getForceMax() const { return _impl->forceMax; }

void PhActuatorComponent3d::setForceMax(float value) {
  if (_impl->forceMax == value)
    return;
  _impl->forceMax = value;
  notifyPropertyChanged("forceMax");
}

float PhActuatorComponent3d::getNoLoadSpeed() const {
  return _impl->noLoadSpeed;
}

void PhActuatorComponent3d::setNoLoadSpeed(float value) {
  value = std::max(0.0f, value);
  if (_impl->noLoadSpeed == value)
    return;
  _impl->noLoadSpeed = value;
  notifyPropertyChanged("noLoadSpeed");
}

PhVector3f PhActuatorComponent3d::getForceGear() const {
  return _impl->forceGear;
}

void PhActuatorComponent3d::setForceGear(const PhVector3f &gear) {
  if (_impl->forceGear == gear)
    return;
  _impl->forceGear = gear;
  notifyPropertyChanged("forceGear");
}

PhVector3f PhActuatorComponent3d::getTorqueGear() const {
  return _impl->torqueGear;
}

void PhActuatorComponent3d::setTorqueGear(const PhVector3f &gear) {
  if (_impl->torqueGear == gear)
    return;
  _impl->torqueGear = gear;
  notifyPropertyChanged("torqueGear");
}

PhRef<PhPhysicsSettingsResource> PhActuatorComponent3d::getSettings() const {
  return _impl->settings;
}

void PhActuatorComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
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
    _impl->targetDeformable = {};
    _impl->sliderCrank = {};
  }
  notifyPropertyChanged("targetTendon");
}

const PhPhysicsSliderCrankDesc &PhActuatorComponent3d::getSliderCrank() const {
  return _impl->sliderCrank;
}

void PhActuatorComponent3d::setSliderCrank(
    PhPhysicsSliderCrankDesc transmission) {
  _impl->sliderCrank = std::move(transmission);
  if (!_impl->sliderCrank.crankBodyId.empty() &&
      !_impl->sliderCrank.sliderBodyId.empty()) {
    _impl->targetJoint = {};
    _impl->targetTendon = {};
    _impl->targetBody = {};
    _impl->targetDeformable = {};
  }
  notifyPropertyChanged("sliderCrank");
}

namespace {
PhNode3d *actuatorBodyNode(const std::string &id) {
  if (auto *object = PhObjectRegistry::resolve(id))
    if (auto *body = dynamic_cast<PhRigidBodyComponent3d *>(object))
      return body->getNode();
  return nullptr;
}

PhVector3f worldPoint(PhNode3d &node, const PhVector3f &local) {
  const PhVector4f point(node.getWorldMatrix() *
                         PhVector4f(local.x(), local.y(), local.z(), 1.0f));
  return {point.x(), point.y(), point.z()};
}
} // namespace

void PhActuatorComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  const auto &transmission = _impl->sliderCrank;
  auto *crankNode = actuatorBodyNode(transmission.crankBodyId);
  auto *sliderNode = actuatorBodyNode(transmission.sliderBodyId);
  if (!crankNode || !sliderNode || transmission.crankLength <= 0.0f)
    return;
  const PhVector3f crank =
      worldPoint(*crankNode, transmission.crankLocalAnchor);
  const PhVector3f slider =
      worldPoint(*sliderNode, transmission.sliderLocalAnchor);
  const PhQuaternionf sliderRotation =
      PhTransformf(sliderNode->getWorldMatrix()).rotation();
  const PhVector3f axis =
      (sliderRotation * transmission.sliderLocalAxis).normalized();
  const auto state =
      phPhysicsSliderCrankState(crank, slider, axis, transmission.crankLength);
  const PhColor linkage(0.5f, 0.4f, 0.8f, 1.0f);
  const PhColor broken(0.0f, 0.6f, 0.2f, 1.0f);
  context.batch.addLine(slider, state.endpoint, 5.0f, linkage);
  context.batch.addLine(state.endpoint, crank, 3.0f,
                        state.broken ? broken : linkage);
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
      .property("targetDeformable", &PhActuatorComponent3d::getTargetDeformable,
                &PhActuatorComponent3d::setTargetDeformable)
      .property("twistEdge", &PhActuatorComponent3d::getTwistEdge,
                &PhActuatorComponent3d::setTwistEdge)
      .property("sliderCrank", &PhActuatorComponent3d::getSliderCrank,
                &PhActuatorComponent3d::setSliderCrank)
      .property("actuatorType", &PhActuatorComponent3d::getActuatorType,
                &PhActuatorComponent3d::setActuatorType)
      .property("gear", &PhActuatorComponent3d::getGear,
                &PhActuatorComponent3d::setGear)
      .property("gain", &PhActuatorComponent3d::getGain,
                &PhActuatorComponent3d::setGain)
      .property("damping", &PhActuatorComponent3d::getDamping,
                &PhActuatorComponent3d::setDamping)
      .property("bias", &PhActuatorComponent3d::getBias,
                &PhActuatorComponent3d::setBias)
      .property("muscle", &PhActuatorComponent3d::getMuscle,
                &PhActuatorComponent3d::setMuscle)
      .property("controlMin", &PhActuatorComponent3d::getControlMin,
                &PhActuatorComponent3d::setControlMin)
      .property("controlMax", &PhActuatorComponent3d::getControlMax,
                &PhActuatorComponent3d::setControlMax)
      .property("forceMin", &PhActuatorComponent3d::getForceMin,
                &PhActuatorComponent3d::setForceMin)
      .property("forceMax", &PhActuatorComponent3d::getForceMax,
                &PhActuatorComponent3d::setForceMax)
      .property("noLoadSpeed", &PhActuatorComponent3d::getNoLoadSpeed,
                &PhActuatorComponent3d::setNoLoadSpeed)
      .property("forceGear", &PhActuatorComponent3d::getForceGear,
                &PhActuatorComponent3d::setForceGear)
      .property("torqueGear", &PhActuatorComponent3d::getTorqueGear,
                &PhActuatorComponent3d::setTorqueGear)
      .property("settings", &PhActuatorComponent3d::getSettings,
                &PhActuatorComponent3d::setSettings)
      .meta(PhMeta::NoClaim, true)
      .property("control", &PhActuatorComponent3d::getControl,
                &PhActuatorComponent3d::setControl);
}
