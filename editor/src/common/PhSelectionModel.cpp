#include "PhSelectionModel.hpp"
#include <PhScene.hpp>

bool PhSelectionModel::Selection::isForScene(const PhScene *candidate) const {
  if (!candidate)
    return false;
  return !sceneId.empty() && candidate->getId() == sceneId;
}

void PhSelectionModel::select(Selection selection) {
  if (selection == _current)
    return;
  _current = selection;
  emit changed(_current);
}

void PhSelectionModel::selectScene(PhScene *scene) {
  select(Selection{Kind::Scene, {}, scene ? scene->getId() : std::string{}});
}

bool PhSelectionModel::selectById(Kind kind, const std::string &objectId,
                                  PhScene *scene) {
  if (kind == Kind::Scene) {
    selectScene(scene);
    return scene != nullptr;
  }
  if (objectId.empty())
    return false;
  select(Selection{kind, objectId, scene ? scene->getId() : std::string{}});
  return true;
}

void PhSelectionModel::clearForScene(const PhScene *scene) {
  if (_current.isForScene(scene))
    clear();
}
