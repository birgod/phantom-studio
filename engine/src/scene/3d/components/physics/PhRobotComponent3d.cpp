#include "scene/3d/components/physics/PhRobotComponent3d.hpp"

#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"

#include <cmath>
#include <functional>
#include <mutex>
#include <vector>

namespace {

// A joint measured this close to its zero has not been posed by the
// simulation yet, rad (or m).
constexpr float kUnposed = 1e-6f;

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
  PhRef<PhSensorSourceResource> device;
  PhRobotMode mode = PhRobotMode::Drive;

  // A joint as the scene started: the node it moves, where that node sat (its
  // zero), and the actuator that drives it in simulation, if any.
  struct Joint {
    PhRef<PhJointComponent3d> joint;
    PhRef<PhActuatorComponent3d> actuator;
    PhNode3d *node = nullptr;
    PhVector3f restPosition = PhVector3f::Zero();
    PhQuaternionf restRotation;
    PhKinematicJoint kinematics;
    // The coordinate, unwrapped: a continuous joint turns past pi.
    float position = 0.0f;
    bool measured = false;
    // Moved by the simulation since the scene started. Until then its node
    // sits at its zero: the scene updates before the first physics step.
    bool posed = false;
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
    // Let go by its device (PhActuator::release): the simulated actuator
    // pushes nothing, as a limp servo, until commanded again.
    bool limp = false;
  };
  std::vector<Joint> joints;
  // Bodies posed from outside to follow.
  std::vector<PhRef<PhRigidBodyComponent3d>> followers;
  PhStatus status;

  void collect(PhNode3d &root) {
    joints.clear();
    std::vector<PhActuatorComponent3d *> actuators;
    const std::function<void(PhNode3d &)> walk = [&](PhNode3d &node) {
      for (auto *joint : node.getComponents<PhJointComponent3d>()) {
        Joint entry;
        entry.kinematics = phKinematicJointOf(*joint);
        if (!entry.kinematics.moves())
          continue;
        entry.joint = joint;
        entry.node = &node;
        // Its zero is where it is saved: IK may be posing it in the editor.
        const PhTransformf &zero = phZeroTransformOf(node);
        entry.restPosition = zero.position();
        entry.restRotation = zero.rotation();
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
    feel(entry, drive, kind);
  }

  // The gains the scene gave it, as `kind` uses them.
  static void feel(const Joint &entry, PhActuatorComponent3d &drive,
                   PhPhysicsActuatorType kind) {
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
    return static_cast<float>(phMeasureJointNode(
        *entry.node, entry.restPosition, entry.restRotation, entry.kinematics,
        entry.measured ? entry.position : 0.0f));
  }

  // Put the node where the joint at `value` puts it.
  static void pose(Joint &entry, float value) {
    phPoseJointNode(*entry.node, entry.restPosition, entry.restRotation,
                    entry.kinematics, value);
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

  void setStatus(PhDiagnostic diagnostic) {
    status.report(std::move(diagnostic));
  }
};

PhRobotComponent3d::PhRobotComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhRobotComponent3d::~PhRobotComponent3d() = default;

PhRef<PhSensorSourceResource> PhRobotComponent3d::getDevice() const {
  return _impl->device.shared();
}

void PhRobotComponent3d::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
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

PhDiagnostic PhRobotComponent3d::getStatus() const {
  return _impl->status.get();
}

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
  bool unconnected = false;
  auto *device = _impl->device.get();
  for (const auto &entry : _impl->joints) {
    const std::string &name = entry.joint->getName();
    status += name + "\t";
    const bool connected =
        device && device->findActuator(name) &&
        !(_impl->mode == PhRobotMode::Drive && !entry.actuator);
    if (!device)
      status += "no device";
    else if (!device->findActuator(name))
      status += "the device has no actuator of this name";
    else if (!connected)
      status += "no actuator component drives this joint";
    else
      status += "connected";
    status += "\n";
    unconnected = unconnected || !connected;
  }
  _impl->setStatus(
      status.empty()
          ? PhDiagnostic::info("no hinge or slider joints below")
          : PhDiagnostic{unconnected ? PhSeverity::Warning : PhSeverity::Ok,
                         status,
                         {}});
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
        value =
            entry.position + (entry.hasReported ? at - entry.reported : 0.0f);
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
      const bool limp = actuator->released();
      if (limp != entry.limp) {
        entry.limp = limp;
        if (limp) {
          drive->setGain(0.0f);
          drive->setDamping(0.0f);
        } else {
          Impl::feel(entry, *drive, drive->getActuatorType());
        }
      }
      if (!limp) {
        Impl::becomeKind(entry, *drive, physicsTypeFor(actuator->type()));
        if (actuator->hasTarget() && drive->getControl() != actuator->target())
          drive->setControl(actuator->target());
      }
    }
    const float previous = entry.position;
    const bool hadMeasure = entry.measured;
    entry.position = Impl::measure(entry);
    entry.measured = true;
    // Before the simulation has posed the joint, its node measures 0 wherever
    // the joint starts; a supervisor holding that would drive it there. It
    // starts where the joint component says.
    if (simulated && !entry.posed) {
      if (std::abs(entry.position) > kUnposed)
        entry.posed = true;
      else
        entry.position = entry.joint->getInitialPosition();
    }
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
