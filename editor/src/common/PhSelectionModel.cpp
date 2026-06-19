#include "PhSelectionModel.hpp"

bool PhSelectionModel::Selection::isForSceneId(
    const std::string &candidateSceneId) const {
  if (candidateSceneId.empty())
    return false;
  return !sceneId.empty() && candidateSceneId == sceneId;
}

void PhSelectionModel::select(Selection selection) {
  if (selection == _current)
    return;
  _current = selection;
  emit changed(_current);
}

void PhSelectionModel::selectSceneId(const std::string &sceneId) {
  select(Selection{Kind::Scene, {}, sceneId});
}

bool PhSelectionModel::selectById(Kind kind, const std::string &objectId,
                                  const std::string &sceneId) {
  if (kind == Kind::Scene) {
    selectSceneId(sceneId);
    return !sceneId.empty();
  }
  if (objectId.empty())
    return false;
  select(Selection{kind, objectId, sceneId});
  return true;
}

void PhSelectionModel::clearForSceneId(const std::string &sceneId) {
  if (!_current.sceneId.empty() && _current.sceneId == sceneId)
    clear();
}
