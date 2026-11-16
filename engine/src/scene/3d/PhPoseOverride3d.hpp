#pragma once

#include "core/PhRef.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <vector>

class PhNode3d;

// Rotations a character IK or a retarget lays over the pose under it -- an
// animation's, or the one the author left -- each step, without ever making
// them that pose; and a position, for the hips a retarget moves, and a scale,
// for a figure made the size of who it follows.
//
// The pose under it is re-read each step: if a node still holds what was
// written over it last step, nothing else has touched it and the pose under it
// is what it was; if something else wrote it since (an animation), that is the
// pose now. Rotation, position and scale are read so each on their own. So an
// IK at half weight stays at half weight instead of creeping towards its target
// a step at a time, and an animation keeps playing under it.
//
// While it holds a node, the node is saved as it stood when first touched
// (PhNode3d::holdSavedPose): what IK or a retarget shows is never saved as the
// pose, with however many layers on it -- the pose under each is the output of
// the one under it, live motion. release() puts the pose under back and lets
// go; the last to let go saves the node as it stands again. An edit to a node
// held so is not saved until it is let go.
class PH_API PhPoseOverride3d {
public:
  PhPoseOverride3d() = default;
  ~PhPoseOverride3d();
  PhPoseOverride3d(const PhPoseOverride3d &) = delete;
  PhPoseOverride3d &operator=(const PhPoseOverride3d &) = delete;

  // The node's rotation under what this writes; puts it back on the node if
  // this step has not written it yet, so a read of the pose sees it.
  PhQuaternionf under(PhNode3d &node);
  // Its position under what this writes, as of the last under().
  PhVector3f underPosition(PhNode3d &node);
  // Writes `rotation` over the node; with a position, that too.
  void write(PhNode3d &node, const PhQuaternionf &rotation);
  void write(PhNode3d &node, const PhQuaternionf &rotation,
             const PhVector3f &position);
  // Writes a scale over the node, leaving its rotation and position.
  void writeScale(PhNode3d &node, const PhVector3f &scale);
  // What this wrote last step comes off, where it is still there; the scene
  // peels every layer, top first, before the content pass
  // (PhComponent3d::peelPose), so a layer reads what the one under it made
  // this step and not its own output of the last.
  void peel();
  // Every node back to the pose under it.
  void release();

private:
  struct Entry {
    PhRef<PhNode3d> node;
    PhQuaternionf under;
    PhVector3f underPosition;
    PhVector3f underScale;
    PhQuaternionf written;
    PhVector3f writtenPosition;
    PhVector3f writtenScale;
    bool hasWritten = false;
    bool wrotePosition = false;
    bool wroteScale = false;
  };
  void put(Entry &entry, PhNode3d &node, const PhQuaternionf &rotation,
           const PhVector3f *position);
  bool rotationStillWritten(const Entry &entry, const PhNode3d &node) const;
  bool positionStillWritten(const Entry &entry, const PhNode3d &node) const;
  bool scaleStillWritten(const Entry &entry, const PhNode3d &node) const;
  void restore(Entry &entry, PhNode3d &node) const;
  Entry &entryOf(PhNode3d &node);
  std::vector<Entry> _entries;
};
