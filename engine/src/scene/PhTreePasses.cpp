#include "scene/PhTreePasses.hpp"

#include "core/PhStepProfile.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <utility>

namespace {

template <PhNode::Pass kPass> struct Answers {
  static bool has(const PhNode &object) { return object.answersTo(kPass); }
};

// Whether what is on a node takes part: the node is enabled, shown, and as far
// as `isUp` asks, and so are all above it.
class Runs {
public:
  Runs(const PhScene &scene, bool (PhNode::*isUp)() const)
      : _scene(scene), _isUp(isUp) {}

  bool operator()(const PhNode &object) {
    if (const auto *component = dynamic_cast<const PhComponent *>(&object)) {
      const PhSceneNode *node = component->ownerNode();
      return node && component->isEnabled() && (component->*_isUp)() &&
             isUp(*node);
    }
    return isUp(static_cast<const PhSceneNode &>(object));
  }

private:
  bool isUp(const PhSceneNode &node) {
    return node.scene() == &_scene && isItself(node) &&
           (!node.parentNode() || isUnder(*node.parentNode()));
  }
  bool isItself(const PhSceneNode &node) const {
    return node.isEnabled() && (node.*_isUp)() && node.isShown();
  }
  // Siblings follow each other: asked once for them, as long as nothing was
  // switched, came or went.
  bool isUnder(const PhSceneNode &parent) {
    const std::pair now(_scene.treeRevision(), _scene.stateRevision());
    if (std::exchange(_parent, &parent) == &parent &&
        std::exchange(_asOf, now) == now)
      return _isParentUp;
    _asOf = now;
    _isParentUp = true;
    for (const PhSceneNode *each = &parent; each && _isParentUp;
         each = each->parentNode())
      _isParentUp = isItself(*each);
    return _isParentUp;
  }

  const PhScene &_scene;
  bool (PhNode::*_isUp)() const;
  const PhSceneNode *_parent = nullptr;
  std::pair<uint64_t, uint64_t> _asOf;
  bool _isParentUp = false;
};

} // namespace

// `visit(object)` for each that answers to the pass; false ends it.
template <PhNode::Pass kPass, typename Visit>
void PhTreePasses::each(const PhScene &scene, const Visit &visit) const {
  Runs runs(scene, kPass == PhNode::Pass::Update ? &PhNode::isStarted
                                                 : &PhNode::isLoaded);
  PhSceneNode *root = scene.rootSceneNode();
  if (!root)
    return;
  const uint64_t before = scene.treeRevision();
  const auto all = _all.entries<PhNode, Answers<kPass>>(scene);
  uint64_t came = 0;
  for (const auto &entry : *all)
    came = std::max(came, entry.came);
  // The roster has only what is on the root.
  if (root->answersTo(kPass) && runs(*root) && !visit(*root))
    return;
  for (const auto &entry : *all)
    if (PhNode *object = entry.object.get();
        object && runs(*object) && !visit(*object))
      return;
  if (scene.treeRevision() == before)
    return;
  const auto now = _all.entries<PhNode, Answers<kPass>>(scene);
  for (const auto &entry : *now)
    if (entry.came > came)
      if (PhNode *object = entry.object.get();
          object && runs(*object) && !visit(*object))
        return;
}

void PhTreePasses::update(const PhScene &scene, double deltaTime) const {
  each<PhNode::Pass::Update>(scene, [&](PhNode &object) {
    PhStepProfile::Work work(object, PhStepWork::Update);
    object.onUpdate(deltaTime);
    return true;
  });
}

void PhTreePasses::updateContent(const PhScene &scene) const {
  each<PhNode::Pass::Content>(scene, [](PhNode &object) {
    PhStepProfile::Work work(object, PhStepWork::Content);
    object.onUpdateContent();
    return true;
  });
}

bool PhTreePasses::hasLiveContent(const PhScene &scene) const {
  bool isLive = false;
  each<PhNode::Pass::LiveContent>(scene, [&](const PhNode &object) {
    isLive = object.hasLiveContent();
    return !isLive;
  });
  return isLive;
}
