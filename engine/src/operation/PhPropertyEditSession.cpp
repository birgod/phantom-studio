#include "PhPropertyEditSession.hpp"
#include "PhCommandServer.hpp"
#include "PhObject.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhSetPropertyCommand.hpp"

void PhPropertyEditSession::applyDirect(PhObject *target,
                                        const std::string &name,
                                        const PhVariant &value) {
  if (!target)
    return;
  if (auto *t = PhTypeRegistry::getType(&typeid(*target))) {
    void *o = target;
    if (auto *p = t->findProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, value);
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
