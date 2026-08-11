#include "PhSelectionModel.hpp"

#include <utility>

bool PhSelectionModel::Selection::isForSceneId(
    const std::string &candidateSceneId) const {
  if (candidateSceneId.empty())
    return false;
  return !sceneId.empty() && candidateSceneId == sceneId;
}

void PhSelectionModel::select(Selection selection) {
  if (selection != _current) {
    _current = std::move(selection);
    emit changed(_current);
  }
  emit activated(_current);
}

void PhSelectionModel::selectSceneId(const std::string &sceneId) {
  select(Selection{Kind::Scene, {}, sceneId});
}

bool PhSelectionModel::selectObjectId(Kind kind, const std::string &objectId,
                                      const std::string &sceneId) {
  if (kind == Kind::Scene || kind == Kind::None)
    return false;
  if (objectId.empty())
    return false;
  select(Selection{kind, objectId, sceneId});
  return true;
}

void PhSelectionModel::requestFocus(Kind kind, const std::string &objectId,
                                    const std::string &sceneId) {
  selectObjectId(kind, objectId, sceneId);
  emit focusRequested(Selection{kind, objectId, sceneId});
}

void PhSelectionModel::clearForSceneId(const std::string &sceneId) {
  if (!_current.sceneId.empty() && _current.sceneId == sceneId)
    clear();
}
