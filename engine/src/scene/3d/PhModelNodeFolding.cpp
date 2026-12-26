#include "scene/3d/PhModelNodeFolding.hpp"

#include "resource/3d/PhSkin3dResource.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

using Node = PhSceneContainer3dResource::Node;

constexpr float kSame = 1e-5f;

bool isAtOrigin(const PhTransformf &at) {
  return at.position().toEigen().cwiseAbs().maxCoeff() < kSame;
}

bool isIdentity(const PhTransformf &at) {
  const Eigen::Matrix3f turned = at.rotation().toEigen().toRotationMatrix() *
                                 at.scale().toEigen().asDiagonal();
  return isAtOrigin(at) && turned.isIdentity(kSame);
}

bool isEmpty(const Node &node) {
  return node.primitiveIds.empty() && node.cameraId.empty() &&
         node.lightId.empty() && node.skinId.empty() && node.placesId.empty();
}

// `inner` as it stands where `outer` does; none when that takes a shear.
std::optional<PhTransformf> joined(const PhTransformf &outer,
                                   const PhTransformf &inner) {
  const Eigen::Vector3f wide = outer.scale().toEigen();
  const Eigen::Matrix3f turn = inner.rotation().toEigen().toRotationMatrix();
  const Eigen::Matrix3f across = turn.transpose() * wide.asDiagonal() * turn;
  const Eigen::Vector3f along = across.diagonal();
  const Eigen::Matrix3f sheared = across - Eigen::Matrix3f(along.asDiagonal());
  if (sheared.cwiseAbs().maxCoeff() > kSame * wide.cwiseAbs().maxCoeff())
    return std::nullopt;
  const Eigen::Vector3f position =
      outer.position().toEigen() +
      outer.rotation().toEigen() *
          wide.cwiseProduct(inner.position().toEigen());
  const Eigen::Vector3f scale = along.cwiseProduct(inner.scale().toEigen());
  PhTransformf result;
  result.setPosition(PhVector3f(position.x(), position.y(), position.z()));
  result.setRotation(outer.rotation() * inner.rotation());
  result.setScale(PhVector3f(scale.x(), scale.y(), scale.z()));
  return result;
}

class Folding {
public:
  explicit Folding(const PhSceneContainer3dResource &model)
      : _nodes(model.nodes()) {
    for (size_t i = 0; i < _nodes.size(); ++i)
      _indexOf.emplace(_nodes[i].id, i);
    for (const auto &skin : model.skins())
      for (const auto &joint : skin.skin->joints())
        use(joint.path);
    for (const auto &animation : model.animations())
      for (const auto &track : animation.clip->tracks()) {
        const std::string_view path = track.path();
        use(path.substr(0, path.find_first_of(":#")));
      }
    for (const auto &body : model.physics().bodies)
      _usedIds.insert(PhSceneContainer3dResource::nodeIdOf(body.node));
    for (const auto &collider : model.physics().colliders)
      _usedIds.insert(PhSceneContainer3dResource::nodeIdOf(collider.node));
  }

  std::vector<Node> run() {
    std::unordered_set<std::string> below;
    for (const Node &node : _nodes)
      below.insert(node.childIds.begin(), node.childIds.end());
    std::vector<size_t> tops;
    for (size_t i = 0; i < _nodes.size(); ++i)
      if (!below.contains(_nodes[i].id))
        tops.push_back(i);
    // One without a root of its own is not one a codec read.
    if (tops.size() != 1)
      return std::move(_nodes);
    foldRoot(tops.front());
    std::vector<Node> kept;
    keep(tops.front(), kept);
    return kept;
  }

private:
  // The node at the path, and all above it.
  void use(std::string_view path) {
    while (!path.empty() && _usedPaths.emplace(path).second) {
      const size_t slash = path.rfind('/');
      path = slash == std::string_view::npos ? std::string_view()
                                             : path.substr(0, slash);
    }
  }

  std::vector<size_t> childrenOf(size_t node) const {
    std::vector<size_t> children;
    for (const std::string &id : _nodes[node].childIds)
      if (const auto it = _indexOf.find(id); it != _indexOf.end())
        children.push_back(it->second);
    return children;
  }

  // Folds what is under the node. True when anything there is used.
  bool foldChildren(size_t node, const std::string &path, bool isAlone) {
    const std::vector<size_t> children = childrenOf(node);
    bool isUsed = false;
    std::vector<std::string> ids;
    for (const size_t child : children) {
      const std::string childPath =
          path.empty() ? _nodes[child].name : path + "/" + _nodes[child].name;
      const auto [stands, used] =
          fold(child, childPath, isAlone && children.size() == 1);
      isUsed |= used;
      ids.push_back(_nodes[stands].id);
    }
    _nodes[node].childIds = std::move(ids);
    return isUsed;
  }

  // The node that stands for this one now, and whether it or one under it is
  // used. `isAlone`: nothing is beside it, nor beside any above it.
  std::pair<size_t, bool> fold(size_t node, const std::string &path,
                               bool isAlone) {
    const bool isUsed = foldChildren(node, path, isAlone) ||
                        _usedPaths.contains(path) ||
                        _usedIds.contains(_nodes[node].id);
    const std::vector<size_t> children = childrenOf(node);
    if (isUsed || children.size() != 1 || !isEmpty(_nodes[node]))
      return {node, isUsed};
    Node &only = _nodes[children.front()];
    const PhTransformf &outer = _nodes[node].transform;
    // The whole model's own place is its root's; any other is a pivot.
    if (!isAlone && !isAtOrigin(outer) && !isAtOrigin(only.transform))
      return {node, false};
    const auto at = joined(outer, only.transform);
    if (!at)
      return {node, false};
    only.transform = *at;
    // The outer one is what the author named, the inner a part of it; but
    // around the whole model it is the tool that wrote the file.
    if (!isAlone)
      only.name = _nodes[node].name;
    return {children.front(), false};
  }

  // The root is what the model is placed by, and stands at its origin: it only
  // takes what does as well.
  void foldRoot(size_t root) {
    const bool isUsed = foldChildren(root, {}, true);
    const std::vector<size_t> children = childrenOf(root);
    if (isUsed || children.size() != 1 || !isEmpty(_nodes[root]) ||
        !isIdentity(_nodes[children.front()].transform))
      return;
    Node only = std::move(_nodes[children.front()]);
    only.id = _nodes[root].id;
    only.name = _nodes[root].name;
    only.transform = _nodes[root].transform;
    _nodes[root] = std::move(only);
  }

  void keep(size_t node, std::vector<Node> &kept) {
    const std::vector<size_t> children = childrenOf(node);
    kept.push_back(std::move(_nodes[node]));
    for (const size_t child : children)
      keep(child, kept);
  }

  std::vector<Node> _nodes;
  std::unordered_map<std::string, size_t> _indexOf;
  std::unordered_set<std::string> _usedPaths;
  std::unordered_set<std::string> _usedIds;
};

} // namespace

std::vector<Node> phFoldedModelNodes(const PhSceneContainer3dResource &model) {
  return Folding(model).run();
}
