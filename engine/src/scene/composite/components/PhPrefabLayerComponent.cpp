#include "scene/composite/components/PhPrefabLayerComponent.hpp"

#include "scene/composite/PhLayer.hpp"
#include "scene/prefab/PhPrefabRegistration.hpp"

#include <algorithm>

std::string PhPrefabLayerComponent::prefab() const { return _use.path(); }
void PhPrefabLayerComponent::setPrefab(const std::string &path) {
  _use.setPath(path);
}
PhVariant PhPrefabLayerComponent::values() const { return _use.values(); }
void PhPrefabLayerComponent::setValues(const PhVariant &values) {
  _use.setValues(values);
}
PhVariant PhPrefabLayerComponent::parameters() const {
  return _use.parameters();
}
PhDiagnostic PhPrefabLayerComponent::status() const { return _use.status(); }

bool PhPrefabLayerComponent::isEditing() const { return _use.isEditing(); }
void PhPrefabLayerComponent::setEditing(bool editing) {
  _use.setEditing(editing);
}
std::vector<std::string> PhPrefabLayerComponent::controls() const {
  return _use.controls();
}
void PhPrefabLayerComponent::setControls(
    const std::vector<std::string> &lines) {
  _use.setControls(lines);
}
std::string PhPrefabLayerComponent::contentId() const {
  return _use.contentId();
}
void PhPrefabLayerComponent::setContentId(const std::string &id) {
  _use.setContentId(id);
}
std::vector<std::string> PhPrefabLayerComponent::exposed() const {
  return _use.shownControls();
}
void PhPrefabLayerComponent::setExposed(const std::vector<std::string> &lines) {
  _use.setShownControls(lines);
}
bool PhPrefabLayerComponent::isExposed(const std::string &objectId,
                                       const std::string &property) const {
  return _use.isLetOut(objectId, property);
}
void PhPrefabLayerComponent::expose(const std::string &objectId,
                                    const std::string &property) {
  _use.letOut(objectId, property);
}
void PhPrefabLayerComponent::unexpose(const std::string &objectId,
                                      const std::string &property) {
  _use.keepIn(objectId, property);
}
bool PhPrefabLayerComponent::savePrefab() { return _use.save(); }
PhPrefabUse &PhPrefabLayerComponent::prefabUse() { return _use; }
void PhPrefabLayerComponent::tell(const char *property) {
  notifyPropertyChanged(property);
}

void PhPrefabLayerComponent::onLoad() { _use.prepare(); }
void PhPrefabLayerComponent::onStop() { _use.renew(); }
void PhPrefabLayerComponent::onOwnerChanged() {
  if (!ownerNode())
    _use.left();
}

void PhPrefabLayerComponent::settle(PhSceneNode &content) {
  auto &made = static_cast<PhLayer &>(content);
  made.setPosition({0.0f, 0.0f});
  made.setRotation(0.0f);
  made.setScale({1.0f, 1.0f});
  fit(made);
}

void PhPrefabLayerComponent::fit(PhLayer &made) {
  PhLayer *here = layer();
  if (!here)
    return;
  if (made.pivot() != here->pivot())
    made.setPivot(here->pivot());
  if (made.size() == here->size())
    return;
  if (std::ranges::any_of(made.allComponents(), [](const auto *component) {
        return component->isEnabled() && component->keepsLayerSize();
      }))
    here->setSize(made.size());
  else
    made.setSize(here->size());
}

void PhPrefabLayerComponent::onUpdateContent() {
  if (PhSceneNode *made = _use.content(); made && !_use.isEditing())
    fit(static_cast<PhLayer &>(*made));
}

PH_REGISTRATION {
  phRegisterPrefab<PhPrefabLayerComponent, PhLayerComponent>(
      "PrefabLayerComponent", "SceneComposite");
}
