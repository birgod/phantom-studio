#include "scene/3d/components/PhPrefabComponent3d.hpp"

#include "scene/3d/PhNode3d.hpp"
#include "scene/prefab/PhPrefabRegistration.hpp"

std::string PhPrefabComponent3d::prefab() const { return _use.path(); }
void PhPrefabComponent3d::setPrefab(const std::string &path) {
  _use.setPath(path);
}
PhVariant PhPrefabComponent3d::values() const { return _use.values(); }
void PhPrefabComponent3d::setValues(const PhVariant &values) {
  _use.setValues(values);
}
PhVariant PhPrefabComponent3d::parameters() const { return _use.parameters(); }
PhDiagnostic PhPrefabComponent3d::status() const { return _use.status(); }

bool PhPrefabComponent3d::isEditing() const { return _use.isEditing(); }
void PhPrefabComponent3d::setEditing(bool editing) { _use.setEditing(editing); }
std::vector<std::string> PhPrefabComponent3d::controls() const {
  return _use.controls();
}
void PhPrefabComponent3d::setControls(const std::vector<std::string> &lines) {
  _use.setControls(lines);
}
std::string PhPrefabComponent3d::contentId() const { return _use.contentId(); }
void PhPrefabComponent3d::setContentId(const std::string &id) {
  _use.setContentId(id);
}
std::vector<std::string> PhPrefabComponent3d::exposed() const {
  return _use.shownControls();
}
void PhPrefabComponent3d::setExposed(const std::vector<std::string> &lines) {
  _use.setShownControls(lines);
}
bool PhPrefabComponent3d::isExposed(const std::string &objectId,
                                    const std::string &property) const {
  return _use.isLetOut(objectId, property);
}
void PhPrefabComponent3d::expose(const std::string &objectId,
                                 const std::string &property) {
  _use.letOut(objectId, property);
}
void PhPrefabComponent3d::unexpose(const std::string &objectId,
                                   const std::string &property) {
  _use.keepIn(objectId, property);
}
bool PhPrefabComponent3d::savePrefab() { return _use.save(); }
PhPrefabUse &PhPrefabComponent3d::prefabUse() { return _use; }
void PhPrefabComponent3d::tell(const char *property) {
  notifyPropertyChanged(property);
}

void PhPrefabComponent3d::onLoad() { _use.prepare(); }
void PhPrefabComponent3d::onStop() { _use.renew(); }
void PhPrefabComponent3d::onOwnerChanged() {
  if (!ownerNode())
    _use.left();
}

void PhPrefabComponent3d::settle(PhSceneNode &content) {
  static_cast<PhNode3d &>(content).transform() = PhTransformf();
}

PH_REGISTRATION {
  phRegisterPrefab<PhPrefabComponent3d, PhComponent3d>("PrefabComponent3d",
                                                       "Scene3d");
}
