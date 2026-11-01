#pragma once

#include "PhApi.hpp"
#include "PhQuaternion.hpp"
#include "PhRef.hpp"
#include <vector>

class PhNode3d;

// Rotations a character IK lays over the pose under it -- an animation's, or
// the one the author left -- each step, without ever making them that pose.
//
// The pose under it is re-read each step: if a node still holds what was
// written over it last step, nothing else has touched it and the pose under it
// is what it was; if something else wrote it since (an animation), that is the
// pose now. So an IK at half weight stays at half weight instead of creeping
// towards its target a step at a time, and an animation keeps playing under it.
//
// While a rotation is written over a node, the node is saved with the pose
// under it (PhNode3d::savedPose): what IK shows is never saved as the pose.
// release() puts the pose under back and saves the node as it stands again.
class PH_API PhPoseOverride3d {
public:
  PhPoseOverride3d() = default;
  ~PhPoseOverride3d() = default;
  PhPoseOverride3d(const PhPoseOverride3d &) = delete;
  PhPoseOverride3d &operator=(const PhPoseOverride3d &) = delete;

  // The node's rotation under what this writes; puts it back on the node if
  // this step has not written it yet, so a read of the pose sees it.
  PhQuaternionf under(PhNode3d &node);
  // Writes `rotation` over the node.
  void write(PhNode3d &node, const PhQuaternionf &rotation);
  // Every node back to the pose under it.
  void release();

private:
  struct Entry {
    PhRef<PhNode3d> node;
    PhQuaternionf under;
    PhQuaternionf written;
    bool hasWritten = false;
  };
  Entry &entryOf(PhNode3d &node);
  std::vector<Entry> _entries;
};
