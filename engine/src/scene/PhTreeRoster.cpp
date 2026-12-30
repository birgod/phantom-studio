#include "scene/PhTreeRoster.hpp"

#include "core/PhObject.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"

#include <algorithm>

namespace {

template <typename Visit> void eachOn(PhSceneNode &node, const Visit &visit) {
  for (size_t i = 0; i < node.componentCount(); ++i)
    visit(*node.nodeComponentAt(i));
}
template <typename Visit>
void eachUnder(PhSceneNode &node, const Visit &visit) {
  for (size_t i = 0; i < node.childCount(); ++i) {
    PhSceneNode &child = *node.childNode(i);
    visit(child);
    eachOn(child, visit);
    eachUnder(child, visit);
  }
}

bool isIn(const PhScene &scene, const PhObject &object) {
  const auto *component = dynamic_cast<const PhComponent *>(&object);
  const PhSceneNode *node = component
                                ? component->ownerNode()
                                : dynamic_cast<const PhSceneNode *>(&object);
  return node && node->scene() == &scene;
}

} // namespace

std::shared_ptr<const void> PhTreeRoster::found(const PhScene &scene,
                                                std::type_index kind,
                                                Kind asked) const {
  const std::lock_guard lock(_mutex);
  follow(scene);
  const auto [place, isNew] = _kinds.try_emplace(kind, std::move(asked));
  Kind &own = place->second;
  if (isNew)
    fill(scene, own);
  if (!own.list)
    own.list = own.listOf(own.items);
  return own.list;
}

void PhTreeRoster::fill(const PhScene &scene, Kind &kind) const {
  if (PhSceneNode *root = scene.rootSceneNode(); root && _objects.empty()) {
    const auto add = [&](PhObject &each) { _objects.push_back(&each); };
    eachOn(*root, add);
    eachUnder(*root, add);
  }
  std::unordered_map<uint64_t, uint64_t> came;
  for (const Item &item : kind.items)
    came.emplace(item.serial, item.came);
  kind.items.clear();
  kind.list = nullptr;
  for (PhObject *object : _objects)
    if (void *as = kind.as(*object)) {
      const auto known = came.find(object->serial());
      kind.items.push_back({PhRef<PhObject>(object), object->serial(), as,
                            known != came.end() ? known->second : ++_came});
    }
}

void PhTreeRoster::follow(const PhScene &scene) const {
  if (_until == scene.treeRevision() && _scene == scene.serial())
    return;
  _objects.clear();
  _changes.clear();
  const bool isOther = std::exchange(_scene, scene.serial()) != scene.serial();
  const bool isTold = scene.treeChanges().since(_until, _changes);
  if (isOther) {
    _kinds.clear();
    return;
  }
  if (!isTold) {
    for (auto &[type, kind] : _kinds)
      fill(scene, kind);
    return;
  }
  for (auto &[type, kind] : _kinds)
    if (std::erase_if(kind.items, [&](const Item &item) {
          const PhObject *object = item.object.get();
          return !object || object->serial() != item.serial ||
                 !isIn(scene, *object);
        }))
      kind.list = nullptr;
  if (_kinds.empty())
    return;
  std::vector<PhObject *> came;
  const auto add = [&](PhObject &each) { came.push_back(&each); };
  for (const PhTreeChange &change : _changes)
    if (PhSceneNode *node = change.find(); node && node->scene() == &scene) {
      eachOn(*node, add);
      if (node == scene.rootSceneNode())
        continue;
      add(*node);
      eachUnder(*node, add);
    }
  if (came.empty())
    return;
  std::ranges::sort(came, {}, &PhObject::serial);
  const auto twice = std::ranges::unique(came);
  came.erase(twice.begin(), twice.end());

  for (auto &[type, kind] : _kinds) {
    // ⚠️ First out with all that is there in another place by now, or is
    // another by now: the rest is in order.
    std::unordered_map<uint64_t, uint64_t> were;
    if (std::erase_if(kind.items, [&](const Item &item) {
          const bool isHere = std::ranges::binary_search(came, item.serial, {},
                                                         &PhObject::serial);
          if (isHere)
            were.emplace(item.serial, item.came);
          return isHere;
        }))
      kind.list = nullptr;
    std::vector<Item> items;
    for (PhObject *object : came)
      if (void *as = kind.as(*object)) {
        const auto known = were.find(object->serial());
        items.push_back({PhRef<PhObject>(object), object->serial(), as,
                         known != were.end() ? known->second : ++_came});
      }
    if (items.empty())
      continue;
    for (Item &item : items) {
      const auto place =
          std::ranges::partition_point(kind.items, [&](const Item &each) {
            return phIsBefore(*each.object.get(), *item.object.get());
          });
      kind.items.insert(place, std::move(item));
    }
    kind.list = nullptr;
  }
}
