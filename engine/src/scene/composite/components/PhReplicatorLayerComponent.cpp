#include "scene/composite/components/PhReplicatorLayerComponent.hpp"

#include "resource/control/PhTableResource.hpp"
#include "scene/prefab/PhReplicatorRegistration.hpp"

std::string PhReplicatorLayerComponent::prefab() const { return _rows.path(); }
void PhReplicatorLayerComponent::setPrefab(const std::string &path) {
  _rows.setPath(path);
}
PhRef<PhTableResource> PhReplicatorLayerComponent::table() const {
  return _rows.table();
}
void PhReplicatorLayerComponent::setTable(PhRef<PhTableResource> table) {
  _rows.setTable(std::move(table));
}
std::string PhReplicatorLayerComponent::key() const { return _rows.key(); }
void PhReplicatorLayerComponent::setKey(const std::string &column) {
  _rows.setKey(column);
}
int PhReplicatorLayerComponent::limit() const { return _rows.limit(); }
void PhReplicatorLayerComponent::setLimit(int limit) { _rows.setLimit(limit); }
int PhReplicatorLayerComponent::count() const { return _rows.count(); }
std::string PhReplicatorLayerComponent::columnOptions() const {
  const auto table = _rows.table().shared();
  return table ? table->columnOptions() : std::string();
}
PhDiagnostic PhReplicatorLayerComponent::status() const {
  return _rows.status();
}
PhPrefabRows &PhReplicatorLayerComponent::prefabRows() { return _rows; }
void PhReplicatorLayerComponent::tell(const char *property) {
  notifyPropertyChanged(property);
}

void PhReplicatorLayerComponent::onLoad() { _rows.prepare(); }
void PhReplicatorLayerComponent::onUpdateContent() { _rows.prepare(); }
bool PhReplicatorLayerComponent::hasLiveContent() const {
  return _rows.isBehind();
}
void PhReplicatorLayerComponent::onOwnerChanged() {
  if (!ownerNode())
    _rows.left();
}

// A layout places it; without one all are where the prefab was saved.
void PhReplicatorLayerComponent::settleRow(PhSceneNode & /*node*/,
                                           size_t /*row*/) {}

PH_REGISTRATION {
  phRegisterReplicator<PhReplicatorLayerComponent, PhLayerComponent>(
      "ReplicatorLayerComponent", "SceneComposite")
      .typeMeta(PhMeta::PresetCompanions, "LayoutLayerComponent");
}
