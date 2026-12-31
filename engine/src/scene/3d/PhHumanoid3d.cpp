#include "scene/3d/PhHumanoid3d.hpp"

#include "core/PhObjectRegistry.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhHumanoidComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhTreeChanges.hpp"

#include <functional>
#include <optional>
#include <vector>

namespace {

uint64_t mix(uint64_t seed, uint64_t value) {
  return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

} // namespace

namespace {

// Down from the root to `node`, as saved or as it stands. Null when the node
// is not under the root.
std::optional<Eigen::Matrix4f> inFrame(const PhNode3d &root,
                                       const PhNode3d *node, bool saved) {
  Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
  for (const PhNode3d *at = node; at; at = at->parent()) {
    if (at == &root)
      return m;
    m = (saved ? phZeroTransformOf(*at) : at->transform())
            .toMatrix()
            .toEigen() *
        m;
  }
  return std::nullopt;
}

PhKinematicPose poseOf(const Eigen::Matrix4f &matrix) {
  const PhTransformf t{PhMatrix4f(matrix)};
  PhKinematicPose out;
  out.position =
      PhVector3d(Eigen::Vector3d(t.position().toEigen().cast<double>()));
  out.rotation = PhQuaterniond(
      Eigen::Quaterniond(t.rotation().toEigen().cast<double>().normalized()));
  return out;
}

} // namespace

const PhHumanoidFigure3d &
PhHumanoidMap3d::resolve(PhNode3d &root,
                         const std::map<std::string, std::string> &overrides) {
  By by;
  if (const PhScene *scene = root.scene())
    by = {.scene = scene->serial(),
          .root = root.serial(),
          .tree = scene->treeChanges().now(),
          .namings = PhObjectRegistry::namings()};
  if (by.scene && by == _by && overrides == _overrides)
    return _figure;
  _by = by;
  _overrides = overrides;

  std::vector<PhNode3d *> nodes;
  std::vector<PhHumanoidJointName> joints;
  uint64_t signature = mix(1, reinterpret_cast<uintptr_t>(&root));
  const std::function<void(PhNode3d &, int)> walk = [&](PhNode3d &node,
                                                        int parent) {
    const int self = static_cast<int>(nodes.size());
    nodes.push_back(&node);
    joints.push_back({node.name(), parent});
    signature = mix(signature, reinterpret_cast<uintptr_t>(&node));
    signature = mix(signature, static_cast<uint64_t>(parent + 1));
    signature = mix(signature, std::hash<std::string>{}(node.name()));
    for (auto *child : node.children())
      walk(*child, self);
  };
  for (auto *child : root.children())
    walk(*child, -1);
  for (const auto &[bone, node] : overrides) {
    signature = mix(signature, std::hash<std::string>{}(bone));
    signature = mix(signature, std::hash<std::string>{}(node));
  }
  if (signature == _signature)
    return _figure;
  _signature = signature;
  ++_count;

  PhHumanoidNodes3d &found = _figure.nodes;
  const auto guessed = phGuessHumanoidBones(joints);
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    found[b] = guessed[b] >= 0 ? nodes[guessed[b]] : nullptr;
  for (const auto &[name, path] : overrides) {
    const auto bone = phHumanoidBoneFromName(name);
    if (!bone)
      continue;
    PhNode3d *node = nullptr;
    if (!path.empty()) {
      node = root.findByPath(path);
      for (size_t i = 0; !node && i < nodes.size(); ++i)
        if (nodes[i]->name() == path)
          node = nodes[i];
    }
    found[static_cast<size_t>(*bone)] = node;
  }
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (const auto m = inFrame(root, found[b], true))
      _figure.rest[b] = poseOf(*m);
    else
      found[b] = nullptr;
  return _figure;
}

const PhHumanoidFigure3d &phHumanoidFigureOf(PhNode3d &root,
                                             PhHumanoidMap3d &fallback) {
  for (auto *humanoid : root.getComponents<PhHumanoidComponent3d>())
    if (humanoid && humanoid->isEnabled())
      return humanoid->figure();
  return fallback.resolve(root);
}

PhHumanoidPose phHumanoidPoseOf(const PhNode3d &root,
                                const PhHumanoidFigure3d &figure) {
  PhHumanoidPose pose;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    const auto now = inFrame(root, figure.nodes[b], false);
    if (!now)
      continue;
    PhHumanoidBonePose &bone = pose.bones[b];
    bone.present = true;
    bone.rest = figure.rest[b];
    bone.now = poseOf(*now);
  }
  return pose;
}
