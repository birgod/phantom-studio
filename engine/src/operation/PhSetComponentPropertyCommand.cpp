#include "PhSetComponentPropertyCommand.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

static PhComponent3d *getComp(PhNode3d *node, size_t idx) {
  if (!node)
    return nullptr;
  auto comps = node->getAllComponents();
  return idx < comps.size() ? comps[idx] : nullptr;
}

static PhPropertyInfo *getProp(PhComponent3d *comp,
                               const std::string &propName) {
  if (!comp)
    return nullptr;
  auto *ti = PhTypeRegistry::getType(&typeid(*comp));
  return ti ? ti->getProperty(propName) : nullptr;
}

PhSetComponentPropertyCommand::PhSetComponentPropertyCommand(
    PhNode3d *node, size_t componentIndex, std::string propertyName,
    PhVariant newValue)
    : _nodeRef(node), _componentIndex(componentIndex),
      _propertyName(std::move(propertyName)), _newValue(std::move(newValue)) {
  if (auto *comp = getComp(node, componentIndex)) {
    if (auto *prop = getProp(comp, _propertyName))
      _oldValue = prop->getValue(comp);
  }
}

void PhSetComponentPropertyCommand::execute() {
  auto *node = _nodeRef.get();
  auto *comp = getComp(node, _componentIndex);
  auto *prop = getProp(comp, _propertyName);
  if (prop && !prop->isReadOnly())
    prop->setValue(comp, _newValue);
}

void PhSetComponentPropertyCommand::undo() {
  auto *node = _nodeRef.get();
  auto *comp = getComp(node, _componentIndex);
  auto *prop = getProp(comp, _propertyName);
  if (prop && !prop->isReadOnly())
    prop->setValue(comp, _oldValue);
}

bool PhSetComponentPropertyCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetComponentPropertyCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get() &&
         o->_componentIndex == _componentIndex &&
         o->_propertyName == _propertyName;
}

void PhSetComponentPropertyCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetComponentPropertyCommand *>(other))
    _newValue = o->_newValue;
}
