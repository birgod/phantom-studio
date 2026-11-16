#pragma once

#include "kinematics/PhHumanoid.hpp"
#include "kinematics/PhKinematicModel.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <functional>
#include <string>
#include <vector>

class PhNode3d;
struct PhHumanoidFigure3d;

// Where a full-body solve is to put one bone of a humanoid figure: a frame in
// the figure root's frame, and how much its position and its turn matter
// against the other goals'.
struct PhFullBodyGoal {
  PhHumanoidBone bone = PhHumanoidBone::Hips;
  PhKinematicPose where;
  double positionWeight = 1.0;
  double rotationWeight = 0.0;
};

struct PhFullBodySolveOptions {
  // The hips may go across and up or down, not only turn.
  bool moveHips = true;
  // What moving the hips costs against turning a limb (PhKinematicJoint::
  // weight): dear, a figure reaches before it walks; cheap, the hips go
  // where the goals put the trunk.
  double hipsCost = 3.0;
  // How much longer a bone may grow, and shorter (to its inverse), to get
  // the goals when turning cannot: 1, never. Dearer than any turn, so only
  // what is out of reach stretches.
  double maxStretch = 1.0;
  // How much of the solve shows over the pose the figure stands in.
  double weight = 1.0;
  // The PhKinematicsServer provider; empty, the default.
  std::string provider;
};

struct PhFullBodySolveResult {
  // Empty when solved; else why not.
  std::string problem;
  bool reached = false;
  // The farthest goal, metres.
  double positionError = 0.0;
  // How far each goal's bone ended from where it was to be, metres: one per
  // goal, in their order.
  std::vector<double> errors;
};

// Writes a bone as solved: its rotation in its parent's frame and, for the
// hips, its position in its parent's space. Parents come first.
using PhFullBodyWriter = std::function<void(
    PhNode3d &node, const PhQuaternionf &rotation, const PhVector3f *position)>;

// A node's frame in `root`'s, without scale: the frame a solve works in.
PH_API PhKinematicPose phFrameInRoot(const PhNode3d &node,
                                     const PhNode3d &root);

// The bones a solve to the goals moves: those from the hips to each goal's.
PH_API std::array<bool, kPhHumanoidBoneCount>
phFullBodyBonesInPlay(const PhHumanoidFigure3d &figure,
                      const std::vector<PhFullBodyGoal> &goals);

// Moves the whole figure under `root` towards the goals at once, from the pose
// it stands in now: the hips free to go and turn, each bone in play a joint
// whose zero is where it is -- the nearest pose that gets there. The trunk
// bends a little at each joint, a shoulder blade less, the limbs as far as
// they go; elbows and knees are hinges bending the way they bend. The bones
// are read as they stand now (the caller puts the pose under back first) and
// written through `write`.
PH_API PhFullBodySolveResult phSolveFullBody3d(
    PhNode3d &root, const PhHumanoidFigure3d &figure,
    const std::vector<PhFullBodyGoal> &goals,
    const PhFullBodySolveOptions &options, const PhFullBodyWriter &write);
