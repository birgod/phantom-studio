#include "PhUrdfDeviceResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include "PhUrdfModel.hpp"

#include <cctype>
#include <memory>
#include <set>
#include <vector>

namespace {

std::set<std::string> namesIn(const std::string &list) {
  std::set<std::string> names;
  std::string name;
  for (const char c : list + " ") {
    if (std::isspace(static_cast<unsigned char>(c)) || c == ',') {
      if (!name.empty())
        names.insert(std::move(name));
      name.clear();
    } else {
      name += c;
    }
  }
  return names;
}

} // namespace

PhUrdfDeviceResource::PhUrdfDeviceResource() = default;

PhUrdfDeviceResource::~PhUrdfDeviceResource() = default;

const std::string &PhUrdfDeviceResource::robot() const { return _robot; }

void PhUrdfDeviceResource::setRobot(const std::string &path) {
  if (_robot == path)
    return;
  _robot = path;
  rebuild();
  notifyPropertyChanged("robot");
}

const std::string &PhUrdfDeviceResource::velocityJoints() const {
  return _velocityJoints;
}

void PhUrdfDeviceResource::setVelocityJoints(const std::string &joints) {
  if (_velocityJoints == joints)
    return;
  _velocityJoints = joints;
  rebuild();
  notifyPropertyChanged("velocityJoints");
}

// Nothing to start: the scene that simulates the robot is the driver.
void PhUrdfDeviceResource::onEnable() { setStreaming(true); }

void PhUrdfDeviceResource::onDisable() { setStreaming(false); }

void PhUrdfDeviceResource::rebuild() {
  std::vector<std::shared_ptr<PhActuator>> actuators;
  PhUrdfRobot robot;
  std::string error;
  if (!_robot.empty()) {
    const std::string file = PhFilePath::toUtf8(PhFilePath::resolve(_robot));
    if (!loadUrdfFile(file, robot, &error))
      PH_LOG_WARN("URDF device: cannot read '{}': {}", _robot, error);
  }
  const auto velocity = namesIn(_velocityJoints);
  using Type = PhUrdfJoint::Type;
  for (const PhUrdfJoint &joint : robot.joints) {
    // A mimic joint follows another; it is not commanded.
    if (!joint.mimic.empty() ||
        (joint.type != Type::Revolute && joint.type != Type::Continuous &&
         joint.type != Type::Prismatic))
      continue;
    const bool atSpeed = velocity.contains(joint.name);
    PhActuatorRange range;
    if (!atSpeed && joint.type != Type::Continuous && joint.hasLimit &&
        joint.upper > joint.lower)
      range = {joint.lower, joint.upper};
    else if (atSpeed && joint.velocity > 0.0f)
      range = {-joint.velocity, joint.velocity};
    auto actuator = std::make_shared<PhActuator>(
        atSpeed ? PhActuatorType::Velocity : PhActuatorType::Position,
        joint.name, range);
    if (joint.type == Type::Prismatic)
      actuator->setMotion(PhActuatorMotion::Linear);
    actuators.push_back(std::move(actuator));
  }
  setActuators(std::move(actuators));
}

PH_REGISTRATION {
  PhType<PhUrdfDeviceResource>("UrdfDeviceResource")
      .module("ROS")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "robot")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .property("robot", &PhUrdfDeviceResource::robot,
                &PhUrdfDeviceResource::setRobot)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "URDF (*.urdf)")
      .meta(PhMeta::Description,
            "The URDF robot whose moving joints become this device's "
            "actuators, named as the joints.")
      .property("velocityJoints", &PhUrdfDeviceResource::velocityJoints,
                &PhUrdfDeviceResource::setVelocityJoints)
      .meta(PhMeta::Description,
            "Joints held at a speed rather than a position -- wheels -- "
            "separated by spaces or commas.");
}
