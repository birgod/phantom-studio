#include "PhPoseOverride3d.hpp"
#include "PhNode3d.hpp"

namespace {

bool same(const PhQuaternionf &a, const PhQuaternionf &b) {
  return a.toEigen().coeffs() == b.toEigen().coeffs();
}

} // namespace

PhPoseOverride3d::Entry &PhPoseOverride3d::entryOf(PhNode3d &node) {
  for (auto &entry : _entries)
    if (entry.node.get() == &node)
      return entry;
  std::erase_if(_entries, [](const Entry &e) { return !e.node.get(); });
  _entries.push_back({PhRef<PhNode3d>(&node), node.transform().rotation(),
                      node.transform().rotation(), false});
  return _entries.back();
}

PhQuaternionf PhPoseOverride3d::under(PhNode3d &node) {
  Entry &entry = entryOf(node);
  const PhQuaternionf now = node.transform().rotation();
  if (entry.hasWritten && same(now, entry.written))
    // Still what was written: the pose under it has not changed. Shown again
    // until this step writes over it.
    node.transform().setRotation(entry.under);
  else
    entry.under = now; // written since by someone else: the pose now
  entry.hasWritten = false;
  return entry.under;
}

void PhPoseOverride3d::write(PhNode3d &node, const PhQuaternionf &rotation) {
  Entry &entry = entryOf(node);
  node.transform().setRotation(rotation);
  // Read back, as the transform stores it (normalised), so next step's
  // comparison is with what is really there.
  entry.written = node.transform().rotation();
  entry.hasWritten = true;
  PhTransformf saved(node.transform().position(), entry.under,
                     node.transform().scale());
  node.setSavedPose(saved);
}

void PhPoseOverride3d::release() {
  for (auto &entry : _entries)
    if (PhNode3d *node = entry.node.get()) {
      if (entry.hasWritten && same(node->transform().rotation(), entry.written))
        node->transform().setRotation(entry.under);
      node->clearSavedPose();
    }
  _entries.clear();
}
