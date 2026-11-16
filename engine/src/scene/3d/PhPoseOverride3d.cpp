#include "scene/3d/PhPoseOverride3d.hpp"

#include "scene/3d/PhNode3d.hpp"

namespace {

bool same(const PhQuaternionf &a, const PhQuaternionf &b) {
  return a.toEigen().coeffs() == b.toEigen().coeffs();
}

bool same(const PhVector3f &a, const PhVector3f &b) {
  return a.toEigen() == b.toEigen();
}

} // namespace

PhPoseOverride3d::Entry &PhPoseOverride3d::entryOf(PhNode3d &node) {
  for (auto &entry : _entries)
    if (entry.node.get() == &node)
      return entry;
  std::erase_if(_entries, [](const Entry &e) { return !e.node.get(); });
  // Held from the first touch, before anything is laid over it: what is saved
  // is the pose as it stood then.
  node.holdSavedPose();
  Entry entry;
  entry.node = PhRef<PhNode3d>(&node);
  entry.under = entry.written = node.transform().rotation();
  entry.underPosition = entry.writtenPosition = node.transform().position();
  entry.underScale = entry.writtenScale = node.transform().scale();
  _entries.push_back(entry);
  return _entries.back();
}

bool PhPoseOverride3d::rotationStillWritten(const Entry &entry,
                                            const PhNode3d &node) const {
  return entry.hasWritten && same(node.transform().rotation(), entry.written);
}

bool PhPoseOverride3d::positionStillWritten(const Entry &entry,
                                            const PhNode3d &node) const {
  return entry.hasWritten && entry.wrotePosition &&
         same(node.transform().position(), entry.writtenPosition);
}

bool PhPoseOverride3d::scaleStillWritten(const Entry &entry,
                                         const PhNode3d &node) const {
  return entry.wroteScale && same(node.transform().scale(), entry.writtenScale);
}

// What this wrote, where it is still there, back to the pose under.
void PhPoseOverride3d::restore(Entry &entry, PhNode3d &node) const {
  if (rotationStillWritten(entry, node))
    node.transform().setRotation(entry.under);
  if (positionStillWritten(entry, node))
    node.transform().setPosition(entry.underPosition);
  if (scaleStillWritten(entry, node))
    node.transform().setScale(entry.underScale);
}

PhQuaternionf PhPoseOverride3d::under(PhNode3d &node) {
  Entry &entry = entryOf(node);
  // Rotation and position each on their own: one layer may turn a bone and
  // another move it (a retarget turns the hips, foot placement lowers them),
  // and a position read as the pose under because the rotation changed would
  // be lowered again every step.
  if (rotationStillWritten(entry, node))
    // Still what was written: the pose under it has not changed. Shown again
    // until this step writes over it.
    node.transform().setRotation(entry.under);
  else
    // Written since by someone else: the pose now.
    entry.under = node.transform().rotation();
  if (positionStillWritten(entry, node))
    node.transform().setPosition(entry.underPosition);
  else
    entry.underPosition = node.transform().position();
  if (scaleStillWritten(entry, node))
    node.transform().setScale(entry.underScale);
  else
    entry.underScale = node.transform().scale();
  entry.hasWritten = false;
  entry.wrotePosition = false;
  entry.wroteScale = false;
  return entry.under;
}

PhVector3f PhPoseOverride3d::underPosition(PhNode3d &node) {
  return entryOf(node).underPosition;
}

void PhPoseOverride3d::put(Entry &entry, PhNode3d &node,
                           const PhQuaternionf &rotation,
                           const PhVector3f *position) {
  node.transform().setRotation(rotation);
  if (position)
    node.transform().setPosition(*position);
  // Read back, as the transform stores it (normalised), so next step's
  // comparison is with what is really there.
  entry.written = node.transform().rotation();
  entry.writtenPosition = node.transform().position();
  entry.hasWritten = true;
  entry.wrotePosition = position != nullptr;
}

void PhPoseOverride3d::write(PhNode3d &node, const PhQuaternionf &rotation) {
  put(entryOf(node), node, rotation, nullptr);
}

void PhPoseOverride3d::write(PhNode3d &node, const PhQuaternionf &rotation,
                             const PhVector3f &position) {
  put(entryOf(node), node, rotation, &position);
}

void PhPoseOverride3d::writeScale(PhNode3d &node, const PhVector3f &scale) {
  Entry &entry = entryOf(node);
  node.transform().setScale(scale);
  entry.writtenScale = node.transform().scale();
  entry.wroteScale = true;
}

void PhPoseOverride3d::peel() {
  for (auto &entry : _entries)
    if (PhNode3d *node = entry.node.get())
      restore(entry, *node);
}

PhPoseOverride3d::~PhPoseOverride3d() {
  for (auto &entry : _entries)
    if (PhNode3d *node = entry.node.get())
      node->dropSavedPose();
}

void PhPoseOverride3d::release() {
  for (auto &entry : _entries)
    if (PhNode3d *node = entry.node.get()) {
      restore(entry, *node);
      node->dropSavedPose();
    }
  _entries.clear();
}
