#include "PhKinematicModel.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr double kPi = std::numbers::pi;

// Into (-pi, pi].
double wrapAngle(double angle) {
  angle = std::remainder(angle, 2.0 * kPi);
  return angle <= -kPi ? angle + 2.0 * kPi : angle;
}

} // namespace

PhKinematicPose PhKinematicPose::operator*(const PhKinematicPose &child) const {
  return {position + rotation.rotate(child.position),
          rotation * child.rotation};
}

PhKinematicPose PhKinematicPose::inverse() const {
  const PhQuaterniond back = rotation.inverse();
  return {back.rotate(-position), back};
}

double PhKinematicJoint::clamp(double coordinate) const {
  return limited() ? std::clamp(coordinate, lower, upper) : coordinate;
}

PhKinematicPose PhKinematicJoint::motion(double coordinate) const {
  switch (type) {
  case PhKinematicJointType::Revolute: {
    // About the anchor, which stays where it is.
    const PhQuaterniond turn(axis, coordinate);
    return {anchor - turn.rotate(anchor), turn};
  }
  case PhKinematicJointType::Prismatic:
    return {axis * coordinate, PhQuaterniond::Identity()};
  default:
    return {};
  }
}

double PhKinematicJoint::coordinateOf(const PhKinematicPose &motion,
                                      double near) const {
  switch (type) {
  case PhKinematicJointType::Revolute: {
    const PhQuaterniond &turn = motion.rotation;
    const double angle = 2.0 * std::atan2(turn.vec().dot(axis), turn.w());
    return near + wrapAngle(angle - near);
  }
  case PhKinematicJointType::Prismatic:
    return motion.position.dot(axis);
  default:
    return 0.0;
  }
}

int PhKinematicModel::findJoint(const std::string &name) const {
  for (size_t i = 0; i < joints.size(); ++i)
    if (joints[i].name == name)
      return static_cast<int>(i);
  return -1;
}

int PhKinematicModel::findLink(const std::string &nameOrId) const {
  if (nameOrId.empty())
    return -1;
  for (size_t i = 0; i < joints.size(); ++i)
    if (joints[i].id == nameOrId)
      return static_cast<int>(i);
  for (size_t i = 0; i < joints.size(); ++i)
    if (joints[i].link == nameOrId)
      return static_cast<int>(i);
  return -1;
}

std::vector<int> PhKinematicModel::coordinateIndices() const {
  std::vector<int> indices(joints.size(), -1);
  int next = 0;
  for (size_t i = 0; i < joints.size(); ++i)
    if (joints[i].moves())
      indices[i] = next++;
  return indices;
}

int PhKinematicModel::coordinateCount() const {
  return static_cast<int>(std::ranges::count_if(
      joints, [](const PhKinematicJoint &joint) { return joint.moves(); }));
}

std::vector<PhKinematicPose>
PhKinematicModel::forward(const std::vector<double> &coordinates) const {
  std::vector<PhKinematicPose> frames(joints.size());
  size_t next = 0;
  for (size_t i = 0; i < joints.size(); ++i) {
    const PhKinematicJoint &joint = joints[i];
    const PhKinematicPose base =
        joint.parent >= 0 ? frames[joint.parent] * joint.origin : joint.origin;
    if (!joint.moves()) {
      frames[i] = base;
      continue;
    }
    const double coordinate =
        next < coordinates.size() ? coordinates[next] : 0.0;
    ++next;
    frames[i] = base * joint.motion(coordinate);
  }
  return frames;
}

bool PhKinematicModel::operator==(const PhKinematicModel &other) const {
  const auto samePose = [](const PhKinematicPose &a, const PhKinematicPose &b) {
    return a.position.toEigen() == b.position.toEigen() &&
           a.rotation.toEigen().coeffs() == b.rotation.toEigen().coeffs();
  };
  return std::ranges::equal(
      joints, other.joints,
      [&](const PhKinematicJoint &a, const PhKinematicJoint &b) {
        return a.name == b.name && a.link == b.link && a.id == b.id &&
               a.type == b.type && a.parent == b.parent &&
               samePose(a.origin, b.origin) &&
               a.axis.toEigen() == b.axis.toEigen() &&
               a.anchor.toEigen() == b.anchor.toEigen() && a.lower == b.lower &&
               a.upper == b.upper;
      });
}

PH_REGISTRATION {
  PhEnum<PhKinematicJointType>("KinematicJointType")
      .module("Kinematics")
      .value("Fixed", PhKinematicJointType::Fixed)
      .value("Revolute", PhKinematicJointType::Revolute)
      .value("Prismatic", PhKinematicJointType::Prismatic);
}
