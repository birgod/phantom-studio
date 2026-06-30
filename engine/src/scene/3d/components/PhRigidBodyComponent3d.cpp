#include "PhRigidBodyComponent3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>

struct PhRigidBodyComponent3d::Impl {
  PhPhysicsBodyMotion motionType = PhPhysicsBodyMotion::Dynamic;
  float mass = 1.0f;
  PhVector3f linearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f angularVelocity{0.0f, 0.0f, 0.0f};
  float gravityScale = 1.0f;
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  uint32_t lockFlags = 0;
};

PhRigidBodyComponent3d::PhRigidBodyComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhRigidBodyComponent3d::~PhRigidBodyComponent3d() = default;

PhPhysicsBodyMotion PhRigidBodyComponent3d::getMotionType() const {
  return _impl->motionType;
}

void PhRigidBodyComponent3d::setMotionType(PhPhysicsBodyMotion motionType) {
  if (_impl->motionType == motionType)
    return;
  _impl->motionType = motionType;
  notifyPropertyChanged("motionType");
}

float PhRigidBodyComponent3d::getMass() const { return _impl->mass; }

void PhRigidBodyComponent3d::setMass(float mass) {
  mass = std::max(0.0f, mass);
  if (_impl->mass == mass)
    return;
  _impl->mass = mass;
  notifyPropertyChanged("mass");
}

PhVector3f PhRigidBodyComponent3d::getLinearVelocity() const {
  return _impl->linearVelocity;
}

void PhRigidBodyComponent3d::setLinearVelocity(const PhVector3f &velocity) {
  if (_impl->linearVelocity == velocity)
    return;
  _impl->linearVelocity = velocity;
  notifyPropertyChanged("linearVelocity");
}

PhVector3f PhRigidBodyComponent3d::getAngularVelocity() const {
  return _impl->angularVelocity;
}

void PhRigidBodyComponent3d::setAngularVelocity(const PhVector3f &velocity) {
  if (_impl->angularVelocity == velocity)
    return;
  _impl->angularVelocity = velocity;
  notifyPropertyChanged("angularVelocity");
}

float PhRigidBodyComponent3d::getGravityScale() const {
  return _impl->gravityScale;
}

void PhRigidBodyComponent3d::setGravityScale(float gravityScale) {
  if (_impl->gravityScale == gravityScale)
    return;
  _impl->gravityScale = gravityScale;
  notifyPropertyChanged("gravityScale");
}

float PhRigidBodyComponent3d::getLinearDamping() const {
  return _impl->linearDamping;
}

void PhRigidBodyComponent3d::setLinearDamping(float damping) {
  damping = std::max(0.0f, damping);
  if (_impl->linearDamping == damping)
    return;
  _impl->linearDamping = damping;
  notifyPropertyChanged("linearDamping");
}

float PhRigidBodyComponent3d::getAngularDamping() const {
  return _impl->angularDamping;
}

void PhRigidBodyComponent3d::setAngularDamping(float damping) {
  damping = std::max(0.0f, damping);
  if (_impl->angularDamping == damping)
    return;
  _impl->angularDamping = damping;
  notifyPropertyChanged("angularDamping");
}

uint32_t PhRigidBodyComponent3d::getLockFlags() const {
  return _impl->lockFlags;
}

void PhRigidBodyComponent3d::setLockFlags(uint32_t flags) {
  if (_impl->lockFlags == flags)
    return;
  _impl->lockFlags = flags;
  notifyPropertyChanged("lockFlags");
}

PH_REGISTRATION {
  PhEnum<PhPhysicsBodyMotion>("PhPhysicsBodyMotion")
      .value("Static", PhPhysicsBodyMotion::Static)
      .value("Kinematic", PhPhysicsBodyMotion::Kinematic)
      .value("Dynamic", PhPhysicsBodyMotion::Dynamic);

  PhType<PhRigidBodyComponent3d>("PhRigidBodyComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Rigid Body")
      .type_meta("presetCategory", "Physics")
      .property("motionType", &PhRigidBodyComponent3d::getMotionType,
                &PhRigidBodyComponent3d::setMotionType)
      .property("mass", &PhRigidBodyComponent3d::getMass,
                &PhRigidBodyComponent3d::setMass)
      .property("linearVelocity", &PhRigidBodyComponent3d::getLinearVelocity,
                &PhRigidBodyComponent3d::setLinearVelocity)
      .property("angularVelocity", &PhRigidBodyComponent3d::getAngularVelocity,
                &PhRigidBodyComponent3d::setAngularVelocity)
      .property("gravityScale", &PhRigidBodyComponent3d::getGravityScale,
                &PhRigidBodyComponent3d::setGravityScale)
      .property("linearDamping", &PhRigidBodyComponent3d::getLinearDamping,
                &PhRigidBodyComponent3d::setLinearDamping)
      .property("angularDamping", &PhRigidBodyComponent3d::getAngularDamping,
                &PhRigidBodyComponent3d::setAngularDamping)
      .property("lockFlags", &PhRigidBodyComponent3d::getLockFlags,
                &PhRigidBodyComponent3d::setLockFlags);
}
