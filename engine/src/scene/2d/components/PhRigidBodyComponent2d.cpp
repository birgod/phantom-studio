#include "scene/2d/components/PhRigidBodyComponent2d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/2d/PhNode2d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;
} // namespace

struct PhRigidBodyComponent2d::Impl {
  PhBody2dMotion motion = PhBody2dMotion::Dynamic;
  float mass = 0.0f;
  float gravityScale = 1.0f;
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  bool fixedRotation = false;
  bool bullet = false;
  bool sleepEnabled = true;
  PhVector2f linearVelocity{0.0f, 0.0f};
  float angularVelocity = 0.0f; // degrees per second

  bool live = false;
  bool awake = true;
  int contacts = 0;
  std::vector<PhPhysics2dPush> pushes;

  void push(PhPhysics2dPush::Kind kind, PhVector2f value = {0.0f, 0.0f},
            float scalar = 0.0f, const PhVector2f *point = nullptr) {
    if (!live)
      return;
    PhPhysics2dPush p;
    p.kind = kind;
    p.value = value;
    p.scalar = scalar;
    if (point) {
      p.point = *point;
      p.atPoint = true;
    }
    pushes.push_back(p);
  }
};

PhRigidBodyComponent2d::PhRigidBodyComponent2d()
    : _impl(std::make_unique<Impl>()) {}
PhRigidBodyComponent2d::~PhRigidBodyComponent2d() = default;

#define PH_BODY_SETTING(Type, Getter, Setter, member, name)                    \
  Type PhRigidBodyComponent2d::Getter() const { return _impl->member; }        \
  void PhRigidBodyComponent2d::Setter(Type value) {                            \
    if (_impl->member == value)                                                \
      return;                                                                  \
    _impl->member = value;                                                     \
    authored(name);                                                            \
  }

PH_BODY_SETTING(PhBody2dMotion, getMotion, setMotion, motion, "motion")
PH_BODY_SETTING(float, getGravityScale, setGravityScale, gravityScale,
                "gravityScale")
PH_BODY_SETTING(bool, getFixedRotation, setFixedRotation, fixedRotation,
                "fixedRotation")
PH_BODY_SETTING(bool, getBullet, setBullet, bullet, "bullet")
PH_BODY_SETTING(bool, getSleepEnabled, setSleepEnabled, sleepEnabled,
                "sleepEnabled")
#undef PH_BODY_SETTING

float PhRigidBodyComponent2d::getMass() const { return _impl->mass; }
void PhRigidBodyComponent2d::setMass(float mass) {
  mass = std::max(mass, 0.0f);
  if (_impl->mass == mass)
    return;
  _impl->mass = mass;
  authored("mass");
}

float PhRigidBodyComponent2d::getLinearDamping() const {
  return _impl->linearDamping;
}
void PhRigidBodyComponent2d::setLinearDamping(float damping) {
  damping = std::max(damping, 0.0f);
  if (_impl->linearDamping == damping)
    return;
  _impl->linearDamping = damping;
  authored("linearDamping");
}

float PhRigidBodyComponent2d::getAngularDamping() const {
  return _impl->angularDamping;
}
void PhRigidBodyComponent2d::setAngularDamping(float damping) {
  damping = std::max(damping, 0.0f);
  if (_impl->angularDamping == damping)
    return;
  _impl->angularDamping = damping;
  authored("angularDamping");
}

PhVector2f PhRigidBodyComponent2d::getLinearVelocity() const {
  return _impl->linearVelocity;
}

// Not an edit of the world: a velocity is a push to the playing body.
void PhRigidBodyComponent2d::setLinearVelocity(const PhVector2f &velocity) {
  if (_impl->linearVelocity == velocity)
    return;
  _impl->linearVelocity = velocity;
  _impl->push(PhPhysics2dPush::Kind::LinearVelocity, velocity);
  notifyPropertyChanged("linearVelocity");
}

float PhRigidBodyComponent2d::getAngularVelocity() const {
  return _impl->angularVelocity;
}

void PhRigidBodyComponent2d::setAngularVelocity(float degreesPerSecond) {
  if (_impl->angularVelocity == degreesPerSecond)
    return;
  _impl->angularVelocity = degreesPerSecond;
  _impl->push(PhPhysics2dPush::Kind::AngularVelocity, {0.0f, 0.0f},
              degreesPerSecond / kDegrees);
  notifyPropertyChanged("angularVelocity");
}

void PhRigidBodyComponent2d::applyForce(const PhVector2f &force) {
  _impl->push(PhPhysics2dPush::Kind::Force, force);
}
void PhRigidBodyComponent2d::applyForceAt(const PhVector2f &force,
                                          const PhVector2f &point) {
  _impl->push(PhPhysics2dPush::Kind::Force, force, 0.0f, &point);
}
void PhRigidBodyComponent2d::applyImpulse(const PhVector2f &impulse) {
  _impl->push(PhPhysics2dPush::Kind::Impulse, impulse);
}
void PhRigidBodyComponent2d::applyImpulseAt(const PhVector2f &impulse,
                                            const PhVector2f &point) {
  _impl->push(PhPhysics2dPush::Kind::Impulse, impulse, 0.0f, &point);
}
void PhRigidBodyComponent2d::applyTorque(float torque) {
  _impl->push(PhPhysics2dPush::Kind::Torque, {0.0f, 0.0f}, torque);
}
void PhRigidBodyComponent2d::applyAngularImpulse(float impulse) {
  _impl->push(PhPhysics2dPush::Kind::AngularImpulse, {0.0f, 0.0f}, impulse);
}

int PhRigidBodyComponent2d::getContactCount() const { return _impl->contacts; }
bool PhRigidBodyComponent2d::isAwake() const { return _impl->awake; }

void PhRigidBodyComponent2d::setLive(bool live) {
  _impl->live = live;
  if (!live) {
    _impl->pushes.clear();
    if (_impl->contacts != 0) {
      _impl->contacts = 0;
      notifyPropertyChanged("contactCount");
    }
  }
}

std::vector<PhPhysics2dPush> PhRigidBodyComponent2d::takePushes() {
  return std::exchange(_impl->pushes, {});
}

void PhRigidBodyComponent2d::receiveState(const PhPhysics2dBodyState &state) {
  if (_impl->linearVelocity != state.linearVelocity) {
    _impl->linearVelocity = state.linearVelocity;
    notifyPropertyChanged("linearVelocity");
  }
  const float degrees = state.angularVelocity * kDegrees;
  if (_impl->angularVelocity != degrees) {
    _impl->angularVelocity = degrees;
    notifyPropertyChanged("angularVelocity");
  }
  if (_impl->awake != state.awake) {
    _impl->awake = state.awake;
    notifyPropertyChanged("awake");
  }
}

void PhRigidBodyComponent2d::addContacts(int delta) {
  _impl->contacts = std::max(0, _impl->contacts + delta);
  notifyPropertyChanged("contactCount");
}

PH_REGISTRATION {
  PhType<PhRigidBodyComponent2d>("RigidBodyComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhPhysicsComponent2d>()
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::NodePreset, "Rigid Body")
      .type_meta(PhMeta::PresetCategory, "2D Physics")
      .type_meta(PhMeta::PresetCompanions, "ColliderComponent2d")
      .type_meta(PhMeta::Description,
                 "Makes its node a body the 2D physics moves; its shapes are "
                 "the colliders on it and below it")
      .begin_enum<PhBody2dMotion>("Body2dMotion")
      .value("Static", PhBody2dMotion::Static)
      .value("Kinematic", PhBody2dMotion::Kinematic)
      .value("Dynamic", PhBody2dMotion::Dynamic)
      .end_enum()
      .property(
          "motion",
          [](const PhRigidBodyComponent2d &c) {
            return static_cast<int>(c.getMotion());
          },
          [](PhRigidBodyComponent2d &c, int v) {
            c.setMotion(static_cast<PhBody2dMotion>(v));
          })
      .meta(PhMeta::Enum, "Body2dMotion")
      .meta(PhMeta::Description,
            "Dynamic: the physics moves it. Kinematic: moving the node moves "
            "it, and it pushes what it meets. Static: it does not move")
      .property("mass", &PhRigidBodyComponent2d::getMass,
                &PhRigidBodyComponent2d::setMass)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Above zero, the mass whatever the colliders' densities make it")
      .property("gravityScale", &PhRigidBodyComponent2d::getGravityScale,
                &PhRigidBodyComponent2d::setGravityScale)
      .property("linearDamping", &PhRigidBodyComponent2d::getLinearDamping,
                &PhRigidBodyComponent2d::setLinearDamping)
      .meta(PhMeta::Min, 0.0)
      .property("angularDamping", &PhRigidBodyComponent2d::getAngularDamping,
                &PhRigidBodyComponent2d::setAngularDamping)
      .meta(PhMeta::Min, 0.0)
      .property("fixedRotation", &PhRigidBodyComponent2d::getFixedRotation,
                &PhRigidBodyComponent2d::setFixedRotation)
      .meta(PhMeta::Description, "Never turns")
      .property("bullet", &PhRigidBodyComponent2d::getBullet,
                &PhRigidBodyComponent2d::setBullet)
      .meta(PhMeta::Description,
            "Fast: does not pass through other moving bodies either")
      .property("sleepEnabled", &PhRigidBodyComponent2d::getSleepEnabled,
                &PhRigidBodyComponent2d::setSleepEnabled)
      .property("linearVelocity", &PhRigidBodyComponent2d::getLinearVelocity,
                &PhRigidBodyComponent2d::setLinearVelocity)
      .meta(PhMeta::Description,
            "World units per second: where it starts, and while playing how "
            "fast it goes")
      .property("angularVelocity", &PhRigidBodyComponent2d::getAngularVelocity,
                &PhRigidBodyComponent2d::setAngularVelocity)
      .meta(PhMeta::Description, "Degrees per second, counter-clockwise")
      .readonly_property("contactCount",
                         &PhRigidBodyComponent2d::getContactCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("awake", &PhRigidBodyComponent2d::isAwake)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("applyForce", &PhRigidBodyComponent2d::applyForce)
      .params({"force"})
      .method("applyForceAt", &PhRigidBodyComponent2d::applyForceAt)
      .params({"force", "point"})
      .method("applyImpulse", &PhRigidBodyComponent2d::applyImpulse)
      .params({"impulse"})
      .method("applyImpulseAt", &PhRigidBodyComponent2d::applyImpulseAt)
      .params({"impulse", "point"})
      .method("applyTorque", &PhRigidBodyComponent2d::applyTorque)
      .params({"torque"})
      .method("applyAngularImpulse",
              &PhRigidBodyComponent2d::applyAngularImpulse)
      .params({"impulse"});
}
