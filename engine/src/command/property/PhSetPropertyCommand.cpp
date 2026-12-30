#include "command/property/PhSetPropertyCommand.hpp"

#include "PhEngine.hpp"
#include "animation/PhPreviewValues.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectChanges.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhPartHolder.hpp"

#include <utility>

void phPropertyEdited(PhObject *target) {
  // Not every setter tells.
  if (target)
    PhObjectChanges::add(target->serial());
  auto *resource = dynamic_cast<PhResource *>(target);
  if (!resource)
    return;
  if (auto *server = PhEngine::instance().findSubsystem<PhResourceServer>())
    server->queueEdited(*resource);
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
  if (auto *type = target->typeInfo()) {
    void *obj = target;
    if (auto *prop = type->resolveProperty(_propertyName, obj, &obj))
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
  auto *type = target->typeInfo();
  if (!type)
    return;
  PhPartHolder::expectEdit(*target);
  if (PhPreviewValues::holds(*target, _propertyName)) {
    PhPreviewValues::setOwn(*target, _propertyName, value);
    if (_afterApply)
      _afterApply(target);
    return;
  }
  void *obj = target;
  if (auto *prop = type->resolveProperty(_propertyName, obj, &obj)) {
    if (!prop->isReadOnly()) {
      if (const PhPropertyResult result = prop->trySetValue(obj, value);
          !result.success) {
        PH_LOG_WARN("{}: {}", target->name(), result.diagnostic);
        return;
      }
      phPropertyEdited(target);
      if (_afterApply)
        _afterApply(target);
    }
  }
}

void PhSetPropertyCommand::execute() {
  PhObject *target = _targetRef.get();
  const bool isUnderShown = !std::exchange(_wasExecuted, true) && target &&
                            PhPreviewValues::holds(*target, _propertyName);
  if (isUnderShown)
    _oldOwn = PhPreviewValues::own(*target, _propertyName);
  applyValue(_newValue);
  // Seen until the clip is shown again, and there for a key to be made of.
  if (isUnderShown)
    PhPropertyEditSession::applyDirect(target, _propertyName, _newValue);
}

void PhSetPropertyCommand::undo() { applyValue(oldOwn()); }

void PhSetPropertyCommand::forEachEdit(const EditVisitor &visit) const {
  if (PhObject *target = _targetRef.get())
    visit(*target, _propertyName, _oldValue, oldOwn());
}

bool PhSetPropertyCommand::canMerge(const PhCommand *other) const {
  if (_mergeKey == 0)
    return false;
  auto *o = dynamic_cast<const PhSetPropertyCommand *>(other);
  return o && o->_mergeKey == _mergeKey && o->_propertyName == _propertyName &&
         o->_targetRef.id() == _targetRef.id();
}

void PhSetPropertyCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetPropertyCommand *>(other))
    _newValue = o->_newValue;
}
