#include "PhSelectionModel.hpp"

void PhSelectionModel::select(const Selection &selection) {
  if (selection == _current)
    return;
  _current = selection;
  emit changed(_current);
}

void PhSelectionModel::select(Kind kind, PhObject *object, PhScene *scene) {
  select(Selection{kind, object, scene});
}

void PhSelectionModel::clearForScene(const PhScene *scene) {
  if (_current.scene == scene && scene)
    clear();
}
