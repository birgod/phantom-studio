#include "scene/PhTreePasses.hpp"

#include "core/PhStepProfile.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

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

// What was switched on or off, came or went is another one of these.
struct AsOf {
  uint64_t scene = 0; // PhObject::serial
  uint64_t tree = 0;
  uint64_t state = 0;
  explicit AsOf(const PhScene &scene)
      : scene(scene.serial()), tree(scene.treeRevision()),
        state(scene.stateRevision()) {}
  bool operator==(const AsOf &) const = default;
};

} // namespace

struct PhTreePasses::Running {
  // Good for as long as nothing went.
  struct Turn {
    PhNode *object = nullptr;
    size_t next = 0; // in the list of all, where the root is the first
  };
  AsOf asOf;
  std::shared_ptr<const std::vector<PhTreeRoster::Entry<PhNode>>> all;
  std::vector<Turn> turns;
};

// `visit(object)` for each that answers to the pass; false ends it.
template <PhNode::Pass kPass, typename Visit>
void PhTreePasses::each(const PhScene &scene, const Visit &visit) const {
  PhSceneNode *root = scene.rootSceneNode();
  if (!root)
    return;
  // ⚠️ Before any of them is asked.
  const AsOf asOf(scene);
  std::shared_ptr<const Running> known;
  {
    const std::lock_guard lock(_mutex);
    known = std::get<static_cast<size_t>(kPass)>(_running);
  }
  size_t next = 0;
  if (known && known->asOf == asOf) {
    for (const auto &turn : known->turns) {
      if (AsOf(scene) != asOf)
        break;
      next = turn.next;
      if (!visit(*turn.object))
        return;
    }
    if (AsOf(scene) == asOf)
      return;
  } else {
    known = nullptr;
  }

  Running running{.asOf = asOf,
                  .all = known ? known->all
                               : _all.entries<PhNode, Answers<kPass>>(scene)};
  const auto &all = *running.all;
  const auto isAtRest = [](const PhNode &object) {
    return !object.script() && object.isAtRest(kPass);
  };
  Runs runs(scene, kPass == PhNode::Pass::Update ? &PhNode::isStarted
                                                 : &PhNode::isLoaded);
  for (; next <= all.size(); ++next) {
    // The roster has only what is on the root.
    PhNode *object = next                     ? all[next - 1].object.get()
                     : root->answersTo(kPass) ? root
                                              : nullptr;
    if (!object || !runs(*object) || isAtRest(*object))
      continue;
    running.turns.push_back({object, next + 1});
    if (!visit(*object))
      return;
  }
  if (AsOf(scene) == asOf) {
    const auto kept = std::make_shared<const Running>(std::move(running));
    const std::lock_guard lock(_mutex);
    std::get<static_cast<size_t>(kPass)>(_running) = kept;
    return;
  }
  if (scene.treeRevision() == asOf.tree)
    return;
  uint64_t came = 0;
  for (const auto &entry : all)
    came = std::max(came, entry.came);
  const auto now = _all.entries<PhNode, Answers<kPass>>(scene);
  for (const auto &entry : *now)
    if (entry.came > came)
      if (PhNode *object = entry.object.get();
          object && runs(*object) && !isAtRest(*object) && !visit(*object))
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
