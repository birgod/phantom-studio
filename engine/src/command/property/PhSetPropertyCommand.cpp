#include "command/property/PhSetPropertyCommand.hpp"

#include "PhEngine.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResource.hpp"
#include "resource/PhResourceServer.hpp"

void phPropertyEdited(PhObject *target) {
  auto *resource = dynamic_cast<PhResource *>(target);
  if (!resource)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhResourceServer>())
    server->queueReload(*resource);
}

PhSetPropertyCommand::PhSetPropertyCommand(PhObject *target,
                                           std::string propertyName,
                                           PhVariant newValue,
                                           uint64_t mergeKey,
                                           ApplyCallback afterApply)
    : _targetRef(target), _propertyName(std::move(propertyName)),
      _newValue(std::move(newValue)), _afterApply(std::move(afterApply)),
      _mergeKey(mergeKey) {
  if (!target)
    return;
  if (auto *type = target->getTypeInfo()) {
    void *obj = target;
    if (auto *prop = type->findProperty(_propertyName, obj, &obj))
      _oldValue = prop->getValue(obj);
  }
}

PhSetPropertyCommand::PhSetPropertyCommand(
    PhObject *target, std::string propertyName, PhVariant oldValue,
    PhVariant newValue, uint64_t mergeKey, ApplyCallback afterApply)
    : _targetRef(target), _propertyName(std::move(propertyName)),
      _oldValue(std::move(oldValue)), _newValue(std::move(newValue)),
      _afterApply(std::move(afterApply)), _mergeKey(mergeKey) {}

void PhSetPropertyCommand::applyValue(const PhVariant &value) {
  auto *target = _targetRef.get();
  if (!target)
    return;
  auto *type = target->getTypeInfo();
  if (!type)
    return;
  void *obj = target;
  if (auto *prop = type->findProperty(_propertyName, obj, &obj)) {
    if (!prop->isReadOnly()) {
      prop->setValue(obj, value);
      phPropertyEdited(target);
      if (_afterApply)
        _afterApply(target);
    }
  }
}

void PhSetPropertyCommand::execute() { applyValue(_newValue); }

void PhSetPropertyCommand::undo() { applyValue(_oldValue); }

bool PhSetPropertyCommand::canMerge(const PhCommand *other) const {
  if (_mergeKey == 0)
    return false;
  auto *o = dynamic_cast<const PhSetPropertyCommand *>(other);
  return o && o->_mergeKey == _mergeKey && o->_propertyName == _propertyName &&
         o->_targetRef.getId() == _targetRef.getId();
}

void PhSetPropertyCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetPropertyCommand *>(other))
    _newValue = o->_newValue;
}
