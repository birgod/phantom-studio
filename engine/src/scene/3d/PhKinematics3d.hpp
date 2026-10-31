#pragma once

#include "PhApi.hpp"
#include "PhKinematicModel.hpp"
#include "PhQuaternion.hpp"
#include "PhTransform.hpp"
#include "PhVector.hpp"

class PhNode3d;
class PhJointComponent3d;

// Between a 3D scene and kinematics: the scene's half of building a model
// (PhKinematicModel knows no node) and of posing nodes from coordinates.

// The kinematic tree below `root`, in its frame: a link for `root` and for
// every node under it, moved by the node's first hinge or slider
// (PhJointComponent3d) and otherwise fixed. Links are named and identified as
// their nodes, joints as their joint components.
//
// A node's zero is where it is saved (PhNode3d::savedPose: where a robot's
// joint sits while the device poses it), else where it stands. Scale is not
// kinematics: offsets are taken as the parent's scale makes them, and a scaled
// link turns as a rigid one.
PH_API PhKinematicModel phKinematicModelOf(const PhNode3d &root);

// The joint a joint component makes -- its kind, axis, anchor and limits -- or
// a fixed one for a kind kinematics does not move. Origin and parent are left
// for the tree to fill in.
PH_API PhKinematicJoint phKinematicJointOf(const PhJointComponent3d &joint);

// Puts a node where `joint` at `coordinate` takes it from its zero.
PH_API void phPoseJointNode(PhNode3d &node, const PhVector3f &restPosition,
                            const PhQuaternionf &restRotation,
                            const PhKinematicJoint &joint, double coordinate);

// Where `joint` is, from how far the node has moved off its zero: the
// coordinate nearest `near` (a revolute joint turns past pi).
PH_API double phMeasureJointNode(const PhNode3d &node,
                                 const PhVector3f &restPosition,
                                 const PhQuaternionf &restRotation,
                                 const PhKinematicJoint &joint, double near);
