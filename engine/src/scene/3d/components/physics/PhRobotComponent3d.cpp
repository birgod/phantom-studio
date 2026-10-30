#include "PhRobotComponent3d.hpp"
#include "PhActuatorComponent3d.hpp"
#include "PhDeviceResource.hpp"
#include "PhJointComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhQuaternion.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhRigidBodyComponent3d.hpp"
#include <cmath>
#include <functional>
#include <mutex>
#include <numbers>
#include <vector>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

// Into (-pi, pi].
float wrapAngle(float angle) {
  angle = std::remainder(angle, 2.0f * kPi);
  return angle <= -kPi ? angle + 2.0f * kPi : angle;
}

PhPhysicsActuatorType physicsTypeFor(PhActuatorType type) {
  switch (type) {
  case PhActuatorType::Velocity:
    return PhPhysicsActuatorType::Velocity;
  case PhActuatorType::Effort:
    return PhPhysicsActuatorType::Motor;
  default:
    return PhPhysicsActuatorType::Position;
  }
}

} // namespace

struct PhRobotComponent3d::Impl {
  PhResourceRef<PhDeviceResource> device;
  PhRobotMode mode = PhRobotMode::Drive;

  // A joint as the scene started: the node it moves, where that node sat (its
  // zero), and the actuator that drives it in simulation, if any.
  struct Joint {
    PhRef<PhJointComponent3d> joint;
    PhRef<PhActuatorComponent3d> actuator;
    PhNode3d *node = nullptr;
    PhVector3f restPosition = PhVector3f::Zero();
    PhQuaternionf restRotation;
    PhVector3f axis = PhVector3f::UnitX();
    PhVector3f anchor = PhVector3f::Zero();
    bool slider = false;
    // The coordinate, unwrapped: a continuous joint turns past pi.
    float position = 0.0f;
    bool measured = false;
    // A wheel's angle as its device last reported it (PhActuator::position),
    // followed by how far it moves: the device's zero is not the joint's.
    float reported = 0.0f;
    bool hasReported = false;
    // The simulated actuator as the scene had it, put back on stop: the device
    // may have made it a velocity servo meanwhile.
    PhPhysicsActuatorType kind = PhPhysicsActuatorType::Position;
    float gain = 0.0f;
    float damping = 0.0f;
    float control = 0.0f;
  };
  std::vector<Joint> joints;
  // Bodies posed from outside to follow.
  std::vector<PhRef<PhRigidBodyComponent3d>> followers;

  mutable std::mutex statusMutex;
  std::string status;

  void collect(PhNode3d &root) {
    joints.clear();
    std::vector<PhActuatorComponent3d *> actuators;
    const std::function<void(PhNode3d &)> walk = [&](PhNode3d &node) {
      for (auto *joint : node.getComponents<PhJointComponent3d>()) {
        const auto type = joint->getJointType();
        if (type != PhPhysicsJointType::Hinge &&
            type != PhPhysicsJointType::Slider)
          continue;
        Joint entry;
        entry.joint = joint;
        entry.node = &node;
        entry.restPosition = node.transform().position();
        entry.restRotation = node.transform().rotation();
        const PhVector3f axis = joint->getAxis();
        entry.axis = axis.lengthSquared() > 0.0f ? axis.normalized()
                                                 : PhVector3f::UnitX();
        entry.anchor = joint->getAnchor();
        entry.slider = type == PhPhysicsJointType::Slider;
        joints.push_back(std::move(entry));
      }
      for (auto *actuator : node.getComponents<PhActuatorComponent3d>())
        actuators.push_back(actuator);
      for (auto *child : node.getChildren())
        walk(*child);
    };
    walk(root);
    for (auto *actuator : actuators)
      for (auto &entry : joints)
        if (actuator->getTargetJoint().get() == entry.joint.get()) {
          entry.actuator = actuator;
          entry.kind = actuator->getActuatorType();
          entry.gain = actuator->getGain();
          entry.damping = actuator->getDamping();
          entry.control = actuator->getControl();
        }
  }

  // Make the simulated actuator the kind the device's is. A servo's damping
  // is the gain it holds a speed with, so a position servo told to turn at a
  // speed keeps its own feel.
  static void becomeKind(Joint &entry, PhActuatorComponent3d &drive,
                         PhPhysicsActuatorType kind) {
    if (drive.getActuatorType() == kind)
      return;
    drive.setActuatorType(kind);
    if (kind == PhPhysicsActuatorType::Velocity) {
      drive.setGain(entry.damping > 0.0f ? entry.damping : entry.gain);
      drive.setDamping(0.0f);
    } else {
      drive.setGain(entry.gain);
      drive.setDamping(entry.damping);
    }
  }

  void restore() {
    for (auto &entry : joints)
      if (auto *drive = entry.actuator.get()) {
        drive->setActuatorType(entry.kind);
        drive->setGain(entry.gain);
        drive->setDamping(entry.damping);
        drive->setControl(entry.control);
      }
  }

  // Where the joint is, from how far its node has moved off its zero.
  static float measure(const Joint &entry) {
    const PhTransformf &now = entry.node->transform();
    if (entry.slider)
      return entry.restRotation.rotateInverse(now.position() - entry.restPosition)
          .dot(entry.axis);
    // The turn about the axis: the twist part of the rotation off its zero.
    const PhQuaternionf turn = entry.restRotation.inverse() * now.rotation();
    const float angle = 2.0f * std::atan2(turn.vec().dot(entry.axis), turn.w());
    return entry.measured
               ? entry.position + wrapAngle(angle - wrapAngle(entry.position))
               : wrapAngle(angle);
  }

  // Put the node where the joint at `value` puts it.
  static void pose(Joint &entry, float value) {
    PhTransformf &transform = entry.node->transform();
    if (entry.slider) {
      transform.setPosition(entry.restPosition +
                            entry.restRotation.rotate(entry.axis * value));
      transform.setRotation(entry.restRotation);
      return;
    }
    // About the anchor, which stays where it is.
    const PhQuaternionf turn(entry.axis, value);
    transform.setRotation(entry.restRotation * turn);
    transform.setPosition(
        entry.restPosition +
        entry.restRotation.rotate(entry.anchor - turn.rotate(entry.anchor)));
  }

  // Every joint back where it was when the scene started, so that starting
  // over measures from the same zeros.
  void rest() {
    for (auto &entry : joints)
      if (entry.node) {
        entry.node->transform().setPosition(entry.restPosition);
        entry.node->transform().setRotation(entry.restRotation);
      }
  }

  void setStatus(std::string text) {
    std::lock_guard<std::mutex> lock(statusMutex);
    status = std::move(text);
  }
};

PhRobotComponent3d::PhRobotComponent3d() : _impl(std::make_unique<Impl>()) {}

PhRobotComponent3d::~PhRobotComponent3d() = default;

PhSharedRef<PhDeviceResource> PhRobotComponent3d::getDevice() const {
  return _impl->device.shared();
}

void PhRobotComponent3d::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  notifyPropertyChanged("device");
}

PhRobotMode PhRobotComponent3d::getMode() const { return _impl->mode; }

void PhRobotComponent3d::setMode(PhRobotMode mode) {
  if (_impl->mode == mode)
    return;
  // Running, it changes over at once: the bodies go back to falling (or stop),
  // the servos get their own kind back, and the joints are taken from here.
  const bool running = isStarted();
  if (running) {
    _impl->rest();
    onStop();
  }
  _impl->mode = mode;
  if (running)
    onStart();
  notifyPropertyChanged("mode");
}

std::string PhRobotComponent3d::getStatus() const {
  std::lock_guard<std::mutex> lock(_impl->statusMutex);
  return _impl->status;
}

// The device runs while a loaded scene uses it, as for every user of a device.
void PhRobotComponent3d::onLoad() { _impl->device.setActive(true); }

void PhRobotComponent3d::onUnload() { _impl->device.setActive(false); }

void PhRobotComponent3d::onStart() {
  PhNode3d *node = getNode();
  if (!node)
    return;
  _impl->collect(*node);

  // A joint's zero is what the scene holds; its angle while this runs is only
  // what the device or the simulation says, and saved it would become the next
  // run's zero.
  for (const auto &entry : _impl->joints) {
    PhTransformf rest;
    rest.setPosition(entry.restPosition);
    rest.setRotation(entry.restRotation);
    entry.node->setSavedPose(rest);
  }

  // Posed from outside, the bodies must not also fall: they follow their
  // nodes instead.
  _impl->followers.clear();
  if (_impl->mode == PhRobotMode::Follow) {
    const std::function<void(PhNode3d &)> walk = [&](PhNode3d &n) {
      for (auto *body : n.getComponents<PhRigidBodyComponent3d>())
        if (body->getMotionType() == PhPhysicsBodyMotion::Dynamic) {
          _impl->followers.emplace_back(body);
          body->setPosedFromOutside(true);
        }
      for (auto *child : n.getChildren())
        walk(*child);
    };
    walk(*node);
  }

  std::string status;
  auto *device = _impl->device.get();
  for (const auto &entry : _impl->joints) {
    const std::string &name = entry.joint->getName();
    status += name + "\t";
    if (!device)
      status += "no device";
    else if (!device->findActuator(name))
      status += "the device has no actuator of this name";
    else if (_impl->mode == PhRobotMode::Drive && !entry.actuator)
      status += "no actuator component drives this joint";
    else
      status += "connected";
    status += "\n";
  }
  _impl->setStatus(status.empty() ? "no hinge or slider joints below" : status);
}

void PhRobotComponent3d::onStop() {
  _impl->restore();
  for (auto &body : _impl->followers)
    if (auto *b = body.get())
      b->setPosedFromOutside(false);
  _impl->followers.clear();
  for (const auto &entry : _impl->joints)
    if (entry.node)
      entry.node->clearSavedPose();
  _impl->joints.clear();
}

void PhRobotComponent3d::onUpdate(double deltaTime) {
  auto *device = _impl->device.get();
  if (!device)
    return;
  const float dt = static_cast<float>(deltaTime);
  const bool simulated = device->isSimulated();

  for (auto &entry : _impl->joints) {
    if (!entry.joint.get())
      continue;
    // Looked up each time, since a device's actuators change with its
    // settings.
    const auto actuator = device->findActuator(entry.joint->getName());
    if (!actuator)
      continue;

    if (_impl->mode == PhRobotMode::Follow) {
      float value;
      if (actuator->type() != PhActuatorType::Velocity) {
        if (!actuator->hasFeedback())
          continue;
        value = actuator->feedback();
      } else if (actuator->hasPosition()) {
        // A wheel that says where it is: turned as far as it moved.
        const float at = actuator->position();
        value = entry.position + (entry.hasReported ? at - entry.reported : 0.0f);
        entry.reported = at;
        entry.hasReported = true;
      } else {
        // One that reports only its speed: turned by that much, which drifts
        // as a measured speed is coarse.
        entry.hasReported = false;
        if (!actuator->hasFeedback())
          continue;
        value = entry.position + actuator->feedback() * dt;
      }
      entry.position = value;
      entry.measured = true;
      Impl::pose(entry, value);
      continue;
    }

    // Drive: the device's command becomes the simulated actuator's control,
    // in the actuator's own kind, and the joint's coordinate goes back.
    if (auto *drive = entry.actuator.get()) {
      Impl::becomeKind(entry, *drive, physicsTypeFor(actuator->type()));
      if (actuator->hasTarget() && drive->getControl() != actuator->target())
        drive->setControl(actuator->target());
    }
    const float previous = entry.position;
    const bool hadMeasure = entry.measured;
    entry.position = Impl::measure(entry);
    entry.measured = true;
    if (simulated)
      actuator->setFeedback(actuator->type() == PhActuatorType::Velocity
                                ? (hadMeasure && dt > 0.0f
                                       ? (entry.position - previous) / dt
                                       : 0.0f)
                                : entry.position);
  }
}

PH_REGISTRATION {
  PhEnum<PhRobotMode>("RobotMode")
      .module("Scene3d")
      .value("Drive", PhRobotMode::Drive)
      .value("Follow", PhRobotMode::Follow);

  PhType<PhRobotComponent3d>("RobotComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Physics")
      .type_meta(PhMeta::Unique, true)
      .property("device", &PhRobotComponent3d::getDevice,
                &PhRobotComponent3d::setDevice)
      .meta(PhMeta::Description,
            "The device whose actuators the robot's joints answer to, matched "
            "by name: its simulation, or the robot's own servos.")
      .property("mode", &PhRobotComponent3d::getMode,
                &PhRobotComponent3d::setMode)
      .meta(PhMeta::Description,
            "Drive: the device's commands move the simulated joints. Follow: "
            "the joints are posed where the device measured them.")
      .readonly_property("status", &PhRobotComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Each joint found when the scene started, and whether the device "
            "drives it.");
}
