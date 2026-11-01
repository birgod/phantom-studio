#include "PhPoseOverride3d.hpp"
#include "PhNode3d.hpp"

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
  Entry entry;
  entry.node = PhRef<PhNode3d>(&node);
  entry.under = entry.written = node.transform().rotation();
  entry.underPosition = entry.writtenPosition = node.transform().position();
  _entries.push_back(entry);
  return _entries.back();
}

bool PhPoseOverride3d::stillWritten(const Entry &entry,
                                    const PhNode3d &node) const {
  return entry.hasWritten && same(node.transform().rotation(), entry.written) &&
         (!entry.wrotePosition ||
          same(node.transform().position(), entry.writtenPosition));
}

PhQuaternionf PhPoseOverride3d::under(PhNode3d &node) {
  Entry &entry = entryOf(node);
  if (stillWritten(entry, node)) {
    // Still what was written: the pose under it has not changed. Shown again
    // until this step writes over it.
    node.transform().setRotation(entry.under);
    if (entry.wrotePosition)
      node.transform().setPosition(entry.underPosition);
  } else {
    // Written since by someone else: the pose now.
    entry.under = node.transform().rotation();
    entry.underPosition = node.transform().position();
  }
  entry.hasWritten = false;
  entry.wrotePosition = false;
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
  node.setSavedPose(PhTransformf(
      entry.wrotePosition ? entry.underPosition : node.transform().position(),
      entry.under, node.transform().scale()));
}

void PhPoseOverride3d::write(PhNode3d &node, const PhQuaternionf &rotation) {
  put(entryOf(node), node, rotation, nullptr);
}

void PhPoseOverride3d::write(PhNode3d &node, const PhQuaternionf &rotation,
                             const PhVector3f &position) {
  put(entryOf(node), node, rotation, &position);
}

void PhPoseOverride3d::release() {
  for (auto &entry : _entries)
    if (PhNode3d *node = entry.node.get()) {
      if (stillWritten(entry, *node)) {
        node->transform().setRotation(entry.under);
        if (entry.wrotePosition)
          node->transform().setPosition(entry.underPosition);
      }
      node->clearSavedPose();
    }
  _entries.clear();
}
