#include "PhSceneObjectSnapshot.hpp"

#include "PhComponent2d.hpp"
#include "PhComponent3d.hpp"
#include "PhGraphNode.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhPropertyInfo.hpp"
#include "PhScene.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>

namespace {
std::vector<std::string> editablePropertyNames(const PhObject &object) {
  std::vector<std::string> out;
  auto *type = PhTypeRegistry::getType(&typeid(object));
  if (!type)
    return out;

  for (size_t i = 0; i < type->getPropertyCount(); ++i) {
    auto *property = type->getPropertyAt(i);
    const std::string name = property->getName();
    if (property->isReadOnly() || name == "id" || name == "runtimeId")
      continue;
    out.push_back(name);
  }
  return out;
}

template <typename Node> int siblingIndexOf(const Node *node) {
  if (!node || !node->getParent())
    return -1;
  auto children = node->getParent()->getChildren();
  const auto it = std::find(children.begin(), children.end(), node);
  return it == children.end() ? -1 : static_cast<int>(it - children.begin());
}
} // namespace

PhSceneObjectSnapshotEntry snapshotSceneObject(const PhObject &object) {
  PhSceneObjectSnapshotEntry entry;
  entry.id = object.getId();

  auto *type = PhTypeRegistry::getType(&typeid(object));
  entry.typeName = type ? type->getName() : "Object";
  entry.name = object.getName().empty() ? entry.typeName : object.getName();
  entry.objectKind = "object";
  entry.editableProperties = editablePropertyNames(object);
  if (auto *node = dynamic_cast<const PhNode3d *>(&object)) {
    entry.objectKind = "node3d";
    if (auto *parent = node->getParent())
      entry.parentId = parent->getId();
    entry.active = node->isActive();
    entry.tag = node->getTag();
    entry.siblingIndex = siblingIndexOf(node);
    entry.hiddenInHierarchy = node->hasFlag(PhNodeFlag::HiddenInHierarchy);
  } else if (auto *node = dynamic_cast<const PhNode2d *>(&object)) {
    entry.objectKind = "node2d";
    if (auto *parent = node->getParent())
      entry.parentId = parent->getId();
    entry.active = node->isActive();
    entry.tag = node->getTag();
    entry.siblingIndex = siblingIndexOf(node);
    entry.hiddenInHierarchy = node->hasFlag(PhNode2dFlag::HiddenInHierarchy);
  } else if (auto *component = dynamic_cast<const PhComponent3d *>(&object)) {
    entry.objectKind = "component3d";
    if (auto *node = component->getNode())
      entry.parentId = node->getId();
  } else if (auto *component = dynamic_cast<const PhComponent2d *>(&object)) {
    entry.objectKind = "component2d";
    if (auto *node = component->getNode())
      entry.parentId = node->getId();
  } else if (dynamic_cast<const PhGraphNode *>(&object)) {
    entry.objectKind = "graphNode";
  }
  return entry;
}

PhSceneObjectSnapshot snapshotSceneObjects(const PhScene &scene) {
  PhSceneObjectSnapshot snapshot;
  for (auto *object : scene.collectObjects()) {
    if (!object)
      continue;
    snapshot.objects.push_back(snapshotSceneObject(*object));
  }
  return snapshot;
}
