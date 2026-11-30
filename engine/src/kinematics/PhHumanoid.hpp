#pragma once

#include "kinematics/PhKinematicModel.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A human figure as retargeting sees it: the bones a body has, whatever a rig
// calls them. The set and the names are VRM 1.0's humanoid bones, so a VRM
// model needs no table and a device that speaks VRM's names (VMC) needs none
// either.
//
// Plain values: built from a scene's nodes, a BVH or a device's skeleton, and
// knowing none of them.
enum class PhHumanoidBone : uint8_t {
  Hips,
  Spine,
  Chest,
  UpperChest,
  Neck,
  Head,
  LeftEye,
  RightEye,
  Jaw,
  LeftUpperLeg,
  LeftLowerLeg,
  LeftFoot,
  LeftToes,
  RightUpperLeg,
  RightLowerLeg,
  RightFoot,
  RightToes,
  LeftShoulder,
  LeftUpperArm,
  LeftLowerArm,
  LeftHand,
  RightShoulder,
  RightUpperArm,
  RightLowerArm,
  RightHand,
  LeftThumbMetacarpal,
  LeftThumbProximal,
  LeftThumbDistal,
  LeftIndexProximal,
  LeftIndexIntermediate,
  LeftIndexDistal,
  LeftMiddleProximal,
  LeftMiddleIntermediate,
  LeftMiddleDistal,
  LeftRingProximal,
  LeftRingIntermediate,
  LeftRingDistal,
  LeftLittleProximal,
  LeftLittleIntermediate,
  LeftLittleDistal,
  RightThumbMetacarpal,
  RightThumbProximal,
  RightThumbDistal,
  RightIndexProximal,
  RightIndexIntermediate,
  RightIndexDistal,
  RightMiddleProximal,
  RightMiddleIntermediate,
  RightMiddleDistal,
  RightRingProximal,
  RightRingIntermediate,
  RightRingDistal,
  RightLittleProximal,
  RightLittleIntermediate,
  RightLittleDistal,
  Count,
};

constexpr size_t kPhHumanoidBoneCount =
    static_cast<size_t>(PhHumanoidBone::Count);

// VRM's name ("leftUpperArm"), and back (case does not matter).
PH_API std::string_view phHumanoidBoneName(PhHumanoidBone bone);
PH_API std::optional<PhHumanoidBone>
phHumanoidBoneFromName(std::string_view name);
// Unity's HumanBodyBones name, which VRM 0.x and VMC use ("LeftThumbProximal",
// any case). The same as VRM 1.0's but for the thumb, which Unity counts one
// bone further out: its Proximal is VRM 1.0's Metacarpal, its Intermediate the
// Proximal.
PH_API std::optional<PhHumanoidBone>
phHumanoidBoneFromUnityName(std::string_view name);

// The bone it hangs from in a full humanoid: the upper chest's is the chest,
// the neck's the upper chest. Count for the hips.
PH_API PhHumanoidBone phHumanoidParent(PhHumanoidBone bone);

// A joint of a rig to be recognised: its name and its parent (an index into
// the same list, earlier or later; -1 for a root).
struct PhHumanoidJointName {
  std::string name;
  int parent = -1;
};

// Which joint is which bone, guessed from the names and the hierarchy, as
// Mixamo, CMU and Perception Neuron BVH, VRoid / VRM, Unreal's mannequin, DAZ,
// 3ds Max's biped and Blender's rigs name them: an index into `joints` per
// bone, -1 for a bone not found. A bone is only taken below the bone it hangs
// from, so a stray name elsewhere is not picked up; of several that fit, the
// one nearest the root wins (Neck over Neck1).
//
// A spine of n bones is the spine, the chest and the upper chest, bottom to
// top (Mixamo's Spine, Spine1, Spine2), unless the rig names its chests; the
// bones between them are left out.
PH_API std::array<int, kPhHumanoidBoneCount>
phGuessHumanoidBones(std::span<const PhHumanoidJointName> joints);

// One bone of a figure, in the figure's own frame (its root: the character
// node, a device's sensor frame): where it is at rest and now. A bone that is
// not there is left out of everything.
struct PhHumanoidBonePose {
  bool present = false;
  PhKinematicPose rest;
  PhKinematicPose now;
  // A device's confidence; a bone at 0 is not tracked and not followed.
  float confidence = 1.0f;
  // Whether `now.rotation` was measured. When it was not (a device that
  // tracks points), phHumanoidSwingFromPositions makes it.
  bool hasRotation = true;
};

struct PhHumanoidPose {
  std::array<PhHumanoidBonePose, kPhHumanoidBoneCount> bones;

  PhHumanoidBonePose &operator[](PhHumanoidBone bone) {
    return bones[static_cast<size_t>(bone)];
  }
  const PhHumanoidBonePose &operator[](PhHumanoidBone bone) const {
    return bones[static_cast<size_t>(bone)];
  }
  bool has(PhHumanoidBone bone) const { return (*this)[bone].present; }
};

// Turns the bones whose rotation was not measured by the swing that takes them
// from pointing at their child at rest to pointing at it now; a bone with no
// child to point at turns with its parent. The hips and the trunk also turn
// about their length as the legs and arms across them do (a figure turning
// round); the head looks where its eyes are and tips as they do, a hand turns
// as the knuckles of its index and little fingers do. The other limbs have no
// twist: a point has none. Points not tracked (confidence 0) are not aimed at,
// and a bone all of whose points to aim at are lost is lost too (confidence
// 0): where it points is not known.
PH_API void phHumanoidSwingFromPositions(PhHumanoidPose &pose);

struct PhHumanoidRetargetOptions {
  // Move the hips as the source's do, scaled from one figure's leg length to
  // the other's; otherwise they stay where the target has them.
  bool translateHips = true;
  // Scale how far the hips travel across the floor by the leg lengths, as a
  // stride is (a taller figure covers more ground). Off, they go where the
  // source's go: an avatar standing where its performer stands. Their height
  // is scaled either way, so the feet stay on the floor.
  bool scaleTravel = true;
  // How much of the hand's roll about the forearm the forearm takes (as the
  // radius does), the hand keeping its turn: 0 all at the wrist, as the
  // source has it may be (a skin pinched there), 1 all in the forearm. Of
  // the whole roll -- the forearm's about its length against the upper arm's
  // and the hand's against the forearm's -- so a source that shares it out
  // already is shared out the same way.
  double forearmTwist = 0.5;
};

// Where a target's bones go to take a source's pose, in the target's frame.
struct PhHumanoidRetarget {
  std::array<std::optional<PhQuaterniond>, kPhHumanoidBoneCount> rotations;
  std::optional<PhVector3d> hipsPosition;
  // Where the hips are across the floor by the neck (else the middle of the
  // shoulders), seen far more often than the hips: as if the trunk stood
  // upright over them, travelling as hipsPosition does. No height -- the
  // component along `up` is 0 (a neck lower is someone sitting, not hips
  // sinking). Given whenever the neck is tracked.
  std::optional<PhVector3d> hipsFromNeck;
  // The target's up, in its frame.
  PhVector3d up = PhVector3d(Eigen::Vector3d::UnitY());
  // Target over source leg length: how far the hips' translation is scaled.
  double scale = 1.0;
  // Where each hand (left, right) reaches, from the middle of the target's
  // shoulders (its upper arms) where they stand, in its frame: as far from
  // there as the source's hand is from the middle of its shoulders, scaled by
  // how far each figure reaches (half its shoulders' width and an arm, at
  // rest). Hands that meet meet and an arm held out is held out, whatever the
  // arms' length; turning the bones alone does neither when the arms are not
  // as long for their body. Given whenever the hand and both shoulders are
  // tracked, the elbow or not -- the hand alone says where the arm reaches.
  std::array<std::optional<PhVector3d>, 2> handReach;
};

// The source's pose on the target: each bone of the target that the source
// has turns as the source's turned from its rest, in the target's frame, and
// a bone the source does not have stays as the target has it (the bones under
// it still go where the source's went).
//
// The two figures need not stand the same way at rest. Each is read in its
// own frame turned to face the way the other faces (from where its arms, legs
// and head are), and each bone of the target is first turned so that it points
// where the source's points at rest -- a target in an A-pose takes a T-pose
// source's motion as its own.
PH_API PhHumanoidRetarget
phRetargetHumanoid(const PhHumanoidPose &source, const PhHumanoidPose &target,
                   const PhHumanoidRetargetOptions &options = {});
