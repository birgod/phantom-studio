#include "PhSelectionModel.hpp"
#include <PhObject.hpp>
#include <PhObjectRegistry.hpp>
#include <PhScene.hpp>

void PhSelectionModel::select(Selection selection) {
  if (selection.object && selection.objectId.empty())
    selection.objectId = selection.object->getId();
  if (selection.scene && selection.sceneId.empty())
    selection.sceneId = selection.scene->getId();
  if (selection == _current)
    return;
  _current = selection;
  emit changed(_current);
}

void PhSelectionModel::select(Kind kind, PhObject *object, PhScene *scene) {
  select(Selection{kind, object, scene});
}

bool PhSelectionModel::selectById(Kind kind, const std::string &objectId,
                                  PhScene *scene) {
  if (kind == Kind::Scene) {
    select(kind, scene, scene);
    return scene != nullptr;
  }
  if (objectId.empty())
    return false;
  auto *object = PhObjectRegistry::resolve(objectId);
  if (!object)
    return false;
  select(Selection{kind, object, scene, objectId,
                   scene ? scene->getId() : std::string{}});
  return true;
}

void PhSelectionModel::clearForScene(const PhScene *scene) {
  if (_current.scene == scene && scene)
    clear();
}
