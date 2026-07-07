#include "PhPropertyEditSession.hpp"
#include "PhCommandServer.hpp"
#include "PhObject.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhSetPropertyCommand.hpp"

namespace {
const PhEnumInfo *enumInfoForProperty(const PhPropertyInfo *property) {
  if (!property)
    return nullptr;
  if (auto *type = property->getType()) {
    if (auto *enumInfo = type->getEnumInfo())
      return enumInfo;
  }
  const PhVariant metadataEnum = property->getMetadata("enum");
  if (!metadataEnum.isValid())
    return nullptr;
  return PhTypeRegistry::getEnumInfoByName(metadataEnum.toString());
}

PhVariant coercePropertyValue(PhObject *target, const std::string &name,
                              const PhVariant &value) {
  if (!target || !value.isString())
    return value;
  if (auto *type = PhTypeRegistry::getType(&typeid(*target))) {
    void *object = target;
    if (auto *property = type->findProperty(name, object, &object)) {
      if (auto *enumInfo = enumInfoForProperty(property))
        return enumInfo->toVariant(enumInfo->fromString(value.toString()));
    }
  }
  return value;
}
} // namespace

void PhPropertyEditSession::applyDirect(PhObject *target,
                                        const std::string &name,
                                        const PhVariant &value) {
  if (!target)
    return;
  if (auto *t = PhTypeRegistry::getType(&typeid(*target))) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, coercePropertyValue(target, name, value));
  }
}

PhVariant PhPropertyEditSession::read(PhObject *target,
                                      const std::string &name) {
  if (!target)
    return {};
  if (auto *t = PhTypeRegistry::getType(&typeid(*target))) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o))
      return p->getValue(o);
  }
  return {};
}

void PhPropertyEditSession::begin() {
  if (_depth++ == 0)
    _captured = false;
  _active = true;
}

void PhPropertyEditSession::end(PhCommandServer *cs) {
  if (_depth == 0)
    return;
  if (--_depth == 0) {
    flush(cs);
    _active = false;
  }
}

void PhPropertyEditSession::flush(PhCommandServer *cs) {
  if (!_captured)
    return;
  _captured = false;
  auto *target = _target.get();
  if (!target || !cs)
    return;
  // No command for a gesture that ended on the same value it started with.
  if (PhReflectionArchive::valueEquals(_oldValue, _newValue))
    return;
  cs->execute(std::make_unique<PhSetPropertyCommand>(
      target, _property, _oldValue, _newValue, 0, _afterApply));
}

void PhPropertyEditSession::apply(PhCommandServer *cs, PhObject *target,
                                  std::string name, PhVariant value,
                                  ApplyCallback afterApply) {
  if (!target)
    return;

  value = coercePropertyValue(target, name, value);

  if (_active) {
    // Switching property/target mid-gesture flushes the previous one.
    if (_captured && (_target.get() != target || _property != name))
      flush(cs);
    if (!_captured) {
      _target = target;
      _property = name;
      _oldValue = read(target, name);
      _afterApply = afterApply;
      _captured = true;
    }
    _newValue = value;
    applyDirect(target, name, value); // live preview, no command yet
    if (afterApply)
      afterApply(target);
    return;
  }

  // No active gesture: a single discrete edit. Skip unchanged values.
  if (PhReflectionArchive::valueEquals(read(target, name), value))
    return;
  if (cs)
    cs->execute(std::make_unique<PhSetPropertyCommand>(
        target, std::move(name), std::move(value), 0, afterApply));
  else {
    applyDirect(target, name, value);
    if (afterApply)
      afterApply(target);
  }
}
