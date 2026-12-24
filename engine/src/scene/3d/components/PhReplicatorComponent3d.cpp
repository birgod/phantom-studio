#include "scene/3d/components/PhReplicatorComponent3d.hpp"

#include "resource/control/PhTableResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "scene/prefab/PhReplicatorRegistration.hpp"

std::string PhReplicatorComponent3d::prefab() const { return _rows.path(); }
void PhReplicatorComponent3d::setPrefab(const std::string &path) {
  _rows.setPath(path);
}
PhRef<PhTableResource> PhReplicatorComponent3d::table() const {
  return _rows.table();
}
void PhReplicatorComponent3d::setTable(PhRef<PhTableResource> table) {
  _rows.setTable(std::move(table));
}
std::string PhReplicatorComponent3d::key() const { return _rows.key(); }
void PhReplicatorComponent3d::setKey(const std::string &column) {
  _rows.setKey(column);
}
int PhReplicatorComponent3d::limit() const { return _rows.limit(); }
void PhReplicatorComponent3d::setLimit(int limit) { _rows.setLimit(limit); }
int PhReplicatorComponent3d::count() const { return _rows.count(); }
std::string PhReplicatorComponent3d::columnOptions() const {
  const auto table = _rows.table().shared();
  return table ? table->columnOptions() : std::string();
}
PhDiagnostic PhReplicatorComponent3d::status() const { return _rows.status(); }
PhPrefabRows &PhReplicatorComponent3d::prefabRows() { return _rows; }
void PhReplicatorComponent3d::tell(const char *property) {
  notifyPropertyChanged(property);
}

void PhReplicatorComponent3d::onLoad() { _rows.prepare(); }
void PhReplicatorComponent3d::onUpdateContent() { _rows.prepare(); }
bool PhReplicatorComponent3d::hasLiveContent() const {
  return _rows.isBehind();
}
void PhReplicatorComponent3d::onOwnerChanged() {
  if (!ownerNode())
    _rows.left();
}

const PhVector3f &PhReplicatorComponent3d::spacing() const { return _spacing; }
void PhReplicatorComponent3d::setSpacing(const PhVector3f &spacing) {
  if (_spacing == spacing)
    return;
  _spacing = spacing;
  _rows.settleAll();
  notifyPropertyChanged("spacing");
}

void PhReplicatorComponent3d::settleRow(PhSceneNode &node, size_t row) {
  PhPrefabUse::pose(node, _rows.path());
  PhTransformf &place = static_cast<PhNode3d &>(node).transform();
  place.setPosition(place.position() + _spacing * static_cast<float>(row));
}

PH_REGISTRATION {
  phRegisterReplicator<PhReplicatorComponent3d, PhComponent3d>(
      "ReplicatorComponent3d", "Scene3d")
      .property("spacing", &PhReplicatorComponent3d::spacing,
                &PhReplicatorComponent3d::setSpacing)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How much further each row is than the one before. A prefab that "
            "lets out where it is can be put by columns of the table instead.");
}
