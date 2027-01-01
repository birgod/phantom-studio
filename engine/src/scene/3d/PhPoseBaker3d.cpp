#include "scene/3d/PhPoseBaker3d.hpp"

#include "animation/PhAnimationBinding.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSkin3dResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace {

constexpr double kFramesPerSecond = 30.0;
// Of one clip; a longer one has them further apart.
constexpr uint32_t kMostFrames = 1800;
// Slower than this it is not going anywhere, only not where it began.
constexpr float kWalks = 0.2f; // metres a second

const PhAnimationComponent3d *animationOn(const PhNode3d &node) {
  if (const auto *found = node.getComponent<PhAnimationComponent3d>())
    return found;
  for (size_t i = 0; i < node.childCount(); ++i)
    if (const PhNode3d *child = node.getChild(i))
      if (const auto *found = animationOn(*child))
        return found;
  return nullptr;
}

} // namespace

PhCopyPoser3d::~PhCopyPoser3d() = default;

struct PhPoseBaker3d::Impl {
  // Everything under the model, parents before their children, and what is
  // under one right after it.
  struct Node {
    const PhNode3d *node = nullptr;
    int parent = -1;
    size_t end = 0; // one past the last under it
    PhMatrix4f rest = PhMatrix4f::Identity();
    // Another in its place for the clips to move.
    std::unique_ptr<PhNode3d> stand;
  };
  std::vector<Node> nodes;
  std::unordered_map<const PhNode3d *, size_t> numbers;
  std::unordered_map<std::string, PhObject *> byPath; // from the Animation

  std::vector<PhPosedClip> posed;
  std::vector<PhBakedPoses::Clip> clips;
  std::vector<Eigen::Matrix4f> still;  // each node's, where nothing plays
  std::vector<Eigen::Matrix4f> frames; // node by node, then frame by frame

  void collect(const PhNode3d &node, int parent) {
    const size_t at = nodes.size();
    numbers.emplace(&node, at);
    nodes.push_back({&node, parent, 0, node.transform().toMatrix(),
                     std::make_unique<PhNode3d>(node.name())});
    for (size_t i = 0; i < node.childCount(); ++i)
      if (const PhNode3d *child = node.getChild(i))
        collect(*child, static_cast<int>(at));
    nodes[at].end = nodes.size();
  }
  // The first of a name is the one that is found, as it is by an Animation.
  void name(const PhNode3d &node, const std::string &path) {
    byPath.try_emplace(path, nodes[numbers.at(&node)].stand.get());
    for (size_t i = 0; i < node.childCount(); ++i)
      if (const PhNode3d *child = node.getChild(i))
        name(*child, path.empty() ? child->name() : path + "/" + child->name());
  }
  void reset() {
    for (Node &node : nodes)
      node.stand->transform() = node.node->transform();
  }
  // Where all of them are in the copy, as the stands are now.
  void place(std::vector<Eigen::Matrix4f> &into) const {
    const size_t first = into.size();
    for (const Node &node : nodes) {
      Eigen::Matrix4f local = node.stand->transform().toMatrix().toEigen();
      if (node.parent < 0) {
        local.topRightCorner<3, 1>() -=
            node.rest.toEigen().topRightCorner<3, 1>();
        into.push_back(local);
      } else {
        into.push_back(into[first + static_cast<size_t>(node.parent)] * local);
      }
    }
  }
  void go(const PhAnimationClip &clip);
};

// All of one clip.
void PhPoseBaker3d::Impl::go(const PhAnimationClip &clip) {
  reset();
  struct Moves {
    const PhAnimationTrack *track;
    PhAnimationBinding binding;
  };
  std::vector<Moves> moves;
  size_t highest = nodes.size(); // of those that are moved along
  for (const PhAnimationTrack &track : clip.tracks()) {
    if (track.empty())
      continue;
    Moves one{&track, PhAnimationBinding(track.path(), {})};
    one.binding.resolve(nullptr, [&](const std::string &path) -> PhObject * {
      const auto found = byPath.find(path);
      return found == byPath.end() ? nullptr : found->second;
    });
    if (!one.binding.valid())
      continue;
    if (one.binding.property() == "position")
      for (size_t i = 0; i < std::min(highest, nodes.size()); ++i)
        if (nodes[i].stand.get() == one.binding.object())
          highest = i;
    moves.push_back(std::move(one));
  }
  const double length = clip.effectiveDuration();
  PhBakedPoses::Clip to;
  to.first =
      static_cast<uint32_t>(nodes.empty() ? 0 : frames.size() / nodes.size());
  to.length = moves.empty() ? 0.0 : length;
  to.frames = to.length > 0.0 ? std::clamp(static_cast<uint32_t>(std::ceil(
                                               to.length * kFramesPerSecond)) +
                                               1,
                                           2u, kMostFrames)
                              : 1;
  const size_t begin = frames.size();
  for (uint32_t i = 0; i < to.frames; ++i) {
    // ⚠️ By the tracks: the clip has its end be its beginning where it loops.
    const double time = to.frames > 1 ? to.length * i / (to.frames - 1) : 0.0;
    for (const Moves &one : moves)
      if (const PhVariant value = one.track->sample(time); value.isValid())
        one.binding.apply(value);
    place(frames);
  }

  // How far it went along the floor comes off again, bit by bit.
  PhPosedClip as{true, to.length, 0.0f};
  if (highest < nodes.size() && to.frames > 1) {
    const auto at = [&](uint32_t frame, size_t node) {
      return Eigen::Map<Eigen::Vector3f>(
          frames[begin + size_t(frame) * nodes.size() + node].col(3).data());
    };
    Eigen::Vector3f way = at(to.frames - 1, highest) - at(0, highest);
    way.y() = 0.0f;
    const float speed = way.norm() / static_cast<float>(to.length);
    as.speed = speed > kWalks ? speed : 0.0f;
    for (uint32_t i = 0; i < to.frames; ++i) {
      const float share =
          static_cast<float>(i) / static_cast<float>(to.frames - 1);
      for (size_t node = highest; node < nodes[highest].end; ++node)
        at(i, node) -= share * way;
    }
  }
  clips.push_back(to);
  posed.push_back(as);
}

PhPoseBaker3d::PhPoseBaker3d(const PhNode3d &top, std::vector<Clip> clips)
    : _impl(std::make_unique<Impl>()) {
  Impl &d = *_impl;
  d.collect(top, -1);
  const PhAnimationComponent3d *animation = animationOn(top);
  const PhNode3d *from = animation ? animation->node() : nullptr;
  d.name(from && d.numbers.contains(from) ? *from : top, "");
  d.reset();
  d.place(d.still);
  for (const Clip &clip : clips) {
    d.go(clip ? *clip : PhAnimationClip());
    d.posed.back().isThere = clip != nullptr;
  }
  for (Impl::Node &node : d.nodes)
    node.stand.reset();
  d.byPath.clear();
}

PhPoseBaker3d::~PhPoseBaker3d() = default;

std::vector<PhCopyPoser3d::Named> PhPoseBaker3d::clipsOn(const PhNode3d &top) {
  std::vector<PhCopyPoser3d::Named> clips;
  const PhAnimationComponent3d *animation = animationOn(top);
  if (!animation)
    return clips;
  for (const auto &playable : animation->playableClips()) {
    if (!playable->isLoaded())
      playable->load();
    for (Clip &clip : playable->allClips())
      if (clip && std::ranges::find(clips, clip, &PhCopyPoser3d::Named::clip) ==
                      clips.end())
        clips.push_back({playable->name(), std::move(clip)});
  }
  return clips;
}

const std::vector<PhPosedClip> &PhPoseBaker3d::clips() const {
  return _impl->posed;
}

std::shared_ptr<const PhBakedPoses>
PhPoseBaker3d::bake(const PhNode3d &node) const {
  const Impl &d = *_impl;
  const auto known = d.numbers.find(&node);
  const auto *shape = node.getComponent<PhMeshComponent3d>();
  if (known == d.numbers.end() || !shape || d.clips.empty())
    return nullptr;
  auto poses = std::make_shared<PhBakedPoses>();
  const size_t self = known->second;
  poses->own = PhMatrix4f(d.still[self]);
  const Eigen::Affine3f own(d.still[self]);
  if (std::abs(own.linear().determinant()) < 1e-20f)
    return nullptr;
  const Eigen::Matrix4f toMesh = own.inverse().matrix();

  const PhRef<PhMesh3dResource> bound = shape->mesh();
  const auto *skinned = node.getEnabledComponent<PhSkinComponent3d>();
  if (skinned && skinned->isBound() && !skinned->restMesh())
    return nullptr; // not worked out yet
  const std::shared_ptr<const PhMesh3d> rest = skinned && skinned->isBound()
                                                   ? skinned->restMesh()
                                               : bound ? bound->mesh()
                                                       : nullptr;
  std::shared_ptr<const PhMesh3d> mesh;
  std::vector<size_t> joints; // by their nodes
  if (skinned && rest && rest->isSkinned()) {
    const PhRef<PhSkin3dResource> skin = skinned->usedSkin();
    const PhRef<PhNode3d> skeleton = skinned->skeleton();
    if (!skin || !skeleton)
      return nullptr;
    for (const auto &joint : skin->joints()) {
      const auto at = d.numbers.find(skeleton->findByPath(joint.path));
      if (at == d.numbers.end())
        return nullptr;
      joints.push_back(at->second);
      poses->binds.push_back(joint.inverseBind);
    }
    mesh = rest;
    poses->influences = rest->influences();
  } else {
    const PhMesh3dResource *drawn = shape->drawnMesh();
    mesh = drawn ? drawn->mesh() : nullptr;
    if (!mesh)
      return nullptr;
    joints.push_back(self);
    poses->binds.push_back(PhMatrix4f::Identity());
    poses->influences.resize(mesh->vertexCount());
  }
  if (joints.empty() || poses->influences.empty())
    return nullptr;

  const size_t frames = d.frames.size() / d.nodes.size();
  poses->joints = static_cast<uint32_t>(joints.size());
  poses->clips = d.clips;
  poses->frames.reserve(frames * joints.size());
  // What each joint carries, as bound.
  std::vector<PhAABB> carried(joints.size());
  const auto *vertices =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
  for (size_t i = 0; i < poses->influences.size(); ++i)
    for (int k = 0; k < 4; ++k)
      if (const auto &follows = poses->influences[i];
          follows.weights[k] > 0.0f && follows.joints[k] < joints.size())
        carried[follows.joints[k]].expand(vertices[i].position);
  bool moves = false;
  for (size_t frame = 0; frame < frames; ++frame)
    for (size_t i = 0; i < joints.size(); ++i) {
      const Eigen::Matrix4f at =
          toMesh * d.frames[frame * d.nodes.size() + joints[i]];
      poses->frames.push_back(PhBakedPoses::Joint::of(at));
      const Eigen::Affine3f whole(at * poses->binds[i].toEigen());
      moves =
          moves || !whole.matrix().isApprox(Eigen::Matrix4f::Identity(), 1e-5f);
      if (const PhAABB &box = carried[i]; box.isValid())
        for (int corner = 0; corner < 8; ++corner)
          poses->bounds.expand(PhVector3f(Eigen::Vector3f(
              whole *
              Eigen::Vector3f(corner & 1 ? box.max.x() : box.min.x(),
                              corner & 2 ? box.max.y() : box.min.y(),
                              corner & 4 ? box.max.z() : box.min.z()))));
    }
  return moves ? poses : nullptr;
}
