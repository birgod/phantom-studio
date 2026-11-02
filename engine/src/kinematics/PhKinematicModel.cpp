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

int PhKinematicJoint::dof() const {
  switch (type) {
  case PhKinematicJointType::Revolute:
  case PhKinematicJointType::Prismatic:
    return 1;
  case PhKinematicJointType::Ball:
    return 3;
  default:
    return 0;
  }
}

bool PhKinematicJoint::limited() const {
  return type == PhKinematicJointType::Ball ? upper > 0.0 || twist > 0.0
                                            : lower < upper;
}

PhVector3d phLimitBallTurn(const PhVector3d &turn, double swing, double twist,
                           const PhVector3d &axis) {
  const double angle = turn.norm();
  if (twist <= 0.0)
    return swing > 0.0 && angle > swing ? PhVector3d(turn * (swing / angle))
                                        : turn;
  const Eigen::Vector3d a = axis.toEigen().normalized();
  const Eigen::Quaterniond q =
      angle > 1e-12 ? Eigen::Quaterniond(
                          Eigen::AngleAxisd(angle, turn.toEigen() / angle))
                    : Eigen::Quaterniond::Identity();
  // q = swing * twist: the twist about the axis first, then the swing.
  const double along = q.vec().dot(a);
  double twistAngle = 2.0 * std::atan2(along, q.w());
  twistAngle = wrapAngle(twistAngle);
  const Eigen::Quaterniond twisted(Eigen::AngleAxisd(twistAngle, a));
  Eigen::Quaterniond swung = q * twisted.inverse();
  if (swung.w() < 0.0)
    swung.coeffs() = -swung.coeffs();
  double swingAngle = 2.0 * std::atan2(swung.vec().norm(), swung.w());
  if (swing > 0.0 && swingAngle > swing && swung.vec().norm() > 1e-12) {
    swung = Eigen::Quaterniond(
        Eigen::AngleAxisd(swing, swung.vec().normalized()));
    swingAngle = swing;
  }
  twistAngle = std::clamp(twistAngle, -twist, twist);
  Eigen::Quaterniond out =
      swung * Eigen::Quaterniond(Eigen::AngleAxisd(twistAngle, a));
  if (out.w() < 0.0)
    out.coeffs() = -out.coeffs();
  const double s = out.vec().norm();
  return PhVector3d(Eigen::Vector3d(
      s > 1e-12 ? Eigen::Vector3d(out.vec() * (2.0 * std::atan2(s, out.w()) / s))
                : Eigen::Vector3d(out.vec() * 2.0)));
}

double PhKinematicJoint::clamp(double coordinate) const {
  return limited() && dof() == 1 ? std::clamp(coordinate, lower, upper)
                                 : coordinate;
}

void PhKinematicJoint::clamp(std::span<double> coordinates) const {
  if (!limited() || coordinates.size() < static_cast<size_t>(dof()))
    return;
  if (type != PhKinematicJointType::Ball) {
    coordinates[0] = clamp(coordinates[0]);
    return;
  }
  const PhVector3d held = phLimitBallTurn(
      PhVector3d(coordinates[0], coordinates[1], coordinates[2]), upper, twist,
      axis);
  for (int i = 0; i < 3; ++i)
    coordinates[i] = held[i];
}

PhKinematicPose PhKinematicJoint::motion(std::span<const double> c) const {
  if (c.size() < static_cast<size_t>(dof()))
    return {};
  switch (type) {
  case PhKinematicJointType::Revolute: {
    // About the anchor, which stays where it is.
    const PhQuaterniond turn(axis, c[0]);
    return {anchor - turn.rotate(anchor), turn};
  }
  case PhKinematicJointType::Prismatic:
    return {axis * c[0], PhQuaterniond::Identity()};
  case PhKinematicJointType::Ball: {
    const PhVector3d vector(c[0], c[1], c[2]);
    const double angle = vector.norm();
    const PhQuaterniond turn = angle > 1e-12
                                   ? PhQuaterniond(vector / angle, angle)
                                   : PhQuaterniond::Identity();
    return {anchor - turn.rotate(anchor), turn};
  }
  default:
    return {};
  }
}

void PhKinematicJoint::coordinatesOf(const PhKinematicPose &motion,
                                     std::span<const double> near,
                                     std::span<double> out) const {
  if (out.size() < static_cast<size_t>(dof()))
    return;
  const double around = near.empty() ? 0.0 : near[0];
  switch (type) {
  case PhKinematicJointType::Revolute: {
    const PhQuaterniond &turn = motion.rotation;
    const double angle = 2.0 * std::atan2(turn.vec().dot(axis), turn.w());
    out[0] = around + wrapAngle(angle - around);
    return;
  }
  case PhKinematicJointType::Prismatic:
    out[0] = motion.position.dot(axis);
    return;
  case PhKinematicJointType::Ball: {
    // The rotation vector: the shorter way round.
    PhQuaterniond turn = motion.rotation.normalized();
    if (turn.w() < 0.0)
      turn = PhQuaterniond(-turn.w(), -turn.x(), -turn.y(), -turn.z());
    const PhVector3d v = turn.vec();
    const double s = v.norm();
    const PhVector3d vector =
        s > 1e-12 ? PhVector3d(v * (2.0 * std::atan2(s, turn.w()) / s))
                  : PhVector3d(v * 2.0);
    for (int i = 0; i < 3; ++i)
      out[i] = vector[i];
    return;
  }
  default:
    return;
  }
}

double PhKinematicJoint::coordinateOf(const PhKinematicPose &motion,
                                      double near) const {
  double out = 0.0;
  coordinatesOf(motion, {&near, 1}, {&out, 1});
  return out;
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
    if (joints[i].moves()) {
      indices[i] = next;
      next += joints[i].dof();
    }
  return indices;
}

int PhKinematicModel::coordinateCount() const {
  int count = 0;
  for (const auto &joint : joints)
    count += joint.dof();
  return count;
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
    double own[3] = {0.0, 0.0, 0.0};
    for (int d = 0; d < joint.dof(); ++d, ++next)
      own[d] = next < coordinates.size() ? coordinates[next] : 0.0;
    frames[i] = base * joint.motion(std::span<const double>(own, joint.dof()));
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
               a.upper == b.upper && a.twist == b.twist &&
               a.weight == b.weight;
      });
}

PH_REGISTRATION {
  PhEnum<PhKinematicJointType>("KinematicJointType")
      .module("Kinematics")
      .value("Fixed", PhKinematicJointType::Fixed)
      .value("Revolute", PhKinematicJointType::Revolute)
      .value("Prismatic", PhKinematicJointType::Prismatic)
      .value("Ball", PhKinematicJointType::Ball);
}
