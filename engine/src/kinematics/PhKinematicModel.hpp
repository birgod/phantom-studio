#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <span>
#include <string>
#include <vector>

// How a joint lets its link move against its parent's.
enum class PhKinematicJointType {
  // Not at all: a link carried along (a tool's tip, a sensor's mount).
  Fixed,
  // About `axis` through `anchor`, by an angle in radians.
  Revolute,
  // Along `axis`, by a distance in metres.
  Prismatic,
  // Any way about `anchor`, as a shoulder or a skeleton's bone turns: three
  // coordinates, the rotation vector (axis times angle, radians) of the turn
  // from the joint's zero.
  Ball,
};

// A rigid frame: where it is and how it is turned, in its parent's frame.
struct PH_API PhKinematicPose {
  PhVector3d position = PhVector3d::Zero();
  PhQuaterniond rotation = PhQuaterniond::Identity();

  // This frame, then `child` inside it.
  PhKinematicPose operator*(const PhKinematicPose &child) const;
  PhKinematicPose inverse() const;
};

// One link of a kinematic tree and the joint that moves it. A link's frame is
// where its joint's coordinate of zero puts it: `origin` in its parent's frame,
// then the joint's own motion.
struct PH_API PhKinematicJoint {
  // The joint's name: what a device names its actuator (arm_shoulder_pan).
  std::string name;
  // The link's name, and the id of what it was built from (a scene node),
  // empty when nothing.
  std::string link;
  std::string id;

  PhKinematicJointType type = PhKinematicJointType::Fixed;
  // Index of the parent in PhKinematicModel::joints, always before this one;
  // -1 for a link fixed to the model's frame.
  int parent = -1;
  PhKinematicPose origin;
  // In the link's frame. The axis is a unit vector.
  PhVector3d axis = PhVector3d::UnitX();
  PhVector3d anchor = PhVector3d::Zero();
  // Limited when lower < upper; otherwise it moves freely (a wheel). A ball
  // joint reads `upper` alone, as the largest angle it turns from its zero
  // (0: freely) -- or, with a `twist`, the largest it swings away from `axis`
  // (the bone's length), its turn about `axis` at most `twist`: a shoulder
  // that swings far and twists little.
  double lower = 0.0;
  double upper = 0.0;
  double twist = 0.0;
  // How much moving it costs against the others: 1 as usual, 4 to move it a
  // quarter as readily (a figure's hips, which could reach anything by
  // walking). A solver spreads the motion so.
  double weight = 1.0;

  // How many coordinates the joint has: 0, 1, or 3 for a ball.
  int dof() const;
  bool moves() const { return dof() > 0; }
  bool limited() const;
  double clamp(double coordinate) const;
  // Its coordinates brought within its limits, in place.
  void clamp(std::span<double> coordinates) const;

  // What the joint at its coordinates does to its link, in the link's frame.
  PhKinematicPose motion(std::span<const double> coordinates) const;
  PhKinematicPose motion(double coordinate) const {
    return motion({&coordinate, 1});
  }
  // The coordinates that made `motion` (for a revolute joint the twist about
  // the axis, the angle unwrapped to the turn nearest `near`).
  void coordinatesOf(const PhKinematicPose &motion,
                     std::span<const double> near, std::span<double> out) const;
  double coordinateOf(const PhKinematicPose &motion, double near = 0.0) const;
};

// A ball joint's turn (a rotation vector from its zero) brought within its
// limits (PhKinematicJoint::upper and twist): the turn about `axis` (a unit
// vector) taken apart from the swing that follows it, each held to its own.
PH_API PhVector3d phLimitBallTurn(const PhVector3d &turn, double swing,
                                  double twist, const PhVector3d &axis);

// A robot or a skeleton as kinematics sees it: links and the joints that move
// them, nothing else. Plain values -- built where the scene is and handed to a
// solver on any thread, or to a plugin, which never sees a node.
//
// A coordinate vector has one element per joint that moves, in the order of
// `joints`.
struct PH_API PhKinematicModel {
  std::vector<PhKinematicJoint> joints;

  // Index of the joint of this name, or of the link of this name or id; -1.
  int findJoint(const std::string &name) const;
  int findLink(const std::string &nameOrId) const;

  // For each joint, its first element in a coordinate vector (a ball joint has
  // three in a row), -1 when it is fixed.
  std::vector<int> coordinateIndices() const;
  int coordinateCount() const;

  // Every link's frame in the model's frame. Coordinates past the end of
  // `coordinates` are zero.
  std::vector<PhKinematicPose>
  forward(const std::vector<double> &coordinates) const;

  // Exactly the same tree: what a solver made for one can solve the other.
  bool operator==(const PhKinematicModel &other) const;
};
