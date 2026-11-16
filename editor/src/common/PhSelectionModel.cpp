#include "common/PhSelectionModel.hpp"

#include <utility>

namespace {

bool isObjectKind(PhSelectionModel::Kind kind) {
  return kind != PhSelectionModel::Kind::None &&
         kind != PhSelectionModel::Kind::Scene;
}

} // namespace

bool PhSelectionModel::Selection::isForSceneId(
    const std::string &candidateSceneId) const {
  if (candidateSceneId.empty())
    return false;
  return !sceneId.empty() && candidateSceneId == sceneId;
}

void PhSelectionModel::select(Selection selection) {
  // Always store: the anchor may have moved even when the set did not.
  const bool changedSet = selection != _current;
  _current = std::move(selection);
  if (changedSet)
    emit changed(_current);
  emit activated(_current);
}

void PhSelectionModel::selectSceneId(const std::string &sceneId) {
  select(Selection{Kind::Scene, sceneId, {}});
}

bool PhSelectionModel::selectObjectId(Kind kind, const std::string &objectId,
                                      const std::string &sceneId) {
  if (!isObjectKind(kind) || objectId.empty())
    return false;
  select(Selection{kind, sceneId, PhSelectionSet(objectId)});
  return true;
}

PhSelectionModel::Selection
PhSelectionModel::base(Kind kind, const std::string &sceneId) const {
  if (_current.kind == kind && _current.sceneId == sceneId)
    return _current;
  return Selection{kind, sceneId, {}};
}

void PhSelectionModel::pick(Kind kind, const std::string &sceneId,
                            std::span<const std::string> objectIds,
                            PhSelectOp op) {
  if (!isObjectKind(kind))
    return;
  if (objectIds.empty()) {
    if (op == PhSelectOp::Replace)
      selectSceneId(sceneId);
    return;
  }
  Selection next = base(kind, sceneId);
  if (op == PhSelectOp::Remove && next.objects.empty())
    return;
  next.objects.apply(op, objectIds);
  // Ctrl+clicking the last selected object away leaves the scene selected,
  // as a click on empty space does.
  if (next.objects.empty()) {
    selectSceneId(sceneId);
    return;
  }
  select(std::move(next));
}

void PhSelectionModel::pickRange(Kind kind, const std::string &sceneId,
                                 const std::string &objectId,
                                 std::span<const std::string> order,
                                 bool additive) {
  if (!isObjectKind(kind) || objectId.empty())
    return;
  Selection next = base(kind, sceneId);
  next.objects.selectRange(objectId, order, additive);
  select(std::move(next));
}

void PhSelectionModel::requestFocus(Kind kind, const std::string &objectId,
                                    const std::string &sceneId) {
  selectObjectId(kind, objectId, sceneId);
  emit focusRequested(Selection{kind, sceneId, PhSelectionSet(objectId)});
}

void PhSelectionModel::clearForSceneId(const std::string &sceneId) {
  if (!_current.sceneId.empty() && _current.sceneId == sceneId)
    clear();
}
