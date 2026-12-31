#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPhysicsReader3d.hpp"
#include "scene/3d/PhPhysicsWriter3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"

#include <algorithm>
#include <utility>
#include <vector>

// The scene's half of the physics boundary: read the tree into a
// PhPhysicsSceneSnapshot the provider can simulate without nodes, and write the
// results back onto the tree. The snapshot type belongs to physics/, so nothing
// of the simulation leaks into the scene beyond this file and the two it hands
// that to.
std::vector<PhPhysicsWorldComponent3d *> PhScene3d::physicsWorlds() const {
  std::vector<PhPhysicsWorldComponent3d *> worlds;
  // Not only those that are active.
  const auto isEditors = [](const PhNode3d *node) {
    for (; node; node = node->parent())
      if (node->hasFlag(PhNodeFlag::EditorOnly))
        return true;
    return false;
  };
  for (auto *world : *_impl->roster.all<PhPhysicsWorldComponent3d>(*this))
    if (world->isEnabled() && !isEditors(world->node()))
      worlds.push_back(world);
  return worlds;
}

PhPhysicsSceneSnapshot PhScene3d::buildPhysicsSnapshot() const {
  const auto worlds = physicsWorlds();
  return buildPhysicsSnapshot(worlds.empty() ? nullptr : worlds.front());
}

PhPhysicsSceneSnapshot
PhScene3d::buildPhysicsSnapshot(const PhPhysicsWorldComponent3d *world) const {
  if (!world)
    return {};
  PhPhysicsSceneSnapshot snapshot =
      std::move(*PhPhysicsReader3d().read(*this, *world));
  // Whoever has it may change it.
  snapshot.structure = 0;
  return snapshot;
}

void PhScene3d::setBodyWorldPose(const std::string &nodeId,
                                 const PhTransformf &worldPose) {
  if (auto *node = dynamic_cast<PhNode3d *>(findObjectById(nodeId)))
    PhPhysicsWriter3d::place(*node, worldPose);
}

void PhScene3d::setBodyWorldPoses(
    std::vector<std::pair<std::string, PhTransformf>> worldPoses) {
  struct PendingPose {
    PhNode3d *node = nullptr;
    const PhTransformf *worldPose = nullptr;
    size_t depth = 0;
  };
  std::vector<PendingPose> pending;
  pending.reserve(worldPoses.size());
  for (const auto &[nodeId, worldPose] : worldPoses)
    if (auto *node = dynamic_cast<PhNode3d *>(findObjectById(nodeId)))
      pending.push_back({node, &worldPose, PhPhysicsWriter3d::depthOf(*node)});
  std::ranges::stable_sort(pending, {}, &PendingPose::depth);
  for (const auto &pose : pending)
    PhPhysicsWriter3d::place(*pose.node, *pose.worldPose);
}

void PhScene3d::applyPhysicsWriteBack(const PhPhysicsWriteBack &writeBack) {
  PhPhysicsWriter3d().apply(*this, writeBack);
}
