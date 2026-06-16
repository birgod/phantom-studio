#include "PhSceneObjectSnapshot.hpp"

#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhObject.hpp"
#include "PhPropertyInfo.hpp"
#include "PhScene.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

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
} // namespace

PhSceneObjectSnapshotEntry snapshotSceneObject(const PhObject &object) {
  PhSceneObjectSnapshotEntry entry;
  entry.id = object.getId();

  auto *type = PhTypeRegistry::getType(&typeid(object));
  entry.typeName = type ? type->getName() : "Object";
  entry.name = object.getName().empty() ? entry.typeName : object.getName();
  entry.editableProperties = editablePropertyNames(object);
  if (auto *node = dynamic_cast<const PhNode3d *>(&object)) {
    entry.active = node->isActive();
    entry.tag = node->getTag();
  } else if (auto *node = dynamic_cast<const PhNode2d *>(&object)) {
    entry.active = node->isActive();
    entry.tag = node->getTag();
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
