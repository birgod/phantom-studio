#include "command/property/PhPropertyEditSession.hpp"

#include "asset/PhAssetServer.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhColor.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/composite/PhLayer.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <memory>
#include <optional>
#include <typeinfo>

namespace {
bool isNumberType(const std::type_info &t) {
  return t == typeid(int) || t == typeid(unsigned) || t == typeid(int64_t) ||
         t == typeid(uint64_t) || t == typeid(int16_t) ||
         t == typeid(uint16_t) || t == typeid(int8_t) || t == typeid(uint8_t) ||
         t == typeid(float) || t == typeid(double);
}

// A number, a truth value or a colour written as text. Nullopt when the
// property holds none of them, so the text goes through untouched; unset when
// it does but the text does not say one.
std::optional<PhVariant> scalarFromText(const PhPropertyInfo &property,
                                        const std::string &text) {
  PhTypeInfo *type = property.type();
  if (!type)
    return std::nullopt;
  const std::type_info &t = type->typeInfo();
  if (t == typeid(bool)) {
    if (text == "true" || text == "1")
      return PhVariant(true);
    if (text == "false" || text == "0")
      return PhVariant(false);
    return PhVariant();
  }
  if (t == typeid(PhColor)) {
    // #rrggbb or #rrggbbaa, as PhColor::toHex writes it.
    const bool hex =
        text.size() > 1 && text[0] == '#' &&
        (text.size() == 7 || text.size() == 9) &&
        std::all_of(text.begin() + 1, text.end(),
                    [](unsigned char c) { return std::isxdigit(c) != 0; });
    return hex ? PhVariant(std::make_shared<PhColor>(text.c_str()))
               : PhVariant();
  }
  if (!isNumberType(t))
    return std::nullopt;
  double number = 0.0;
  if (text.empty() || PhString::parseDouble(text, number) != text.size())
    return PhVariant();
  return PhVariant(number);
}

// Unset when the value cannot be what the property holds -- the caller then
// leaves the property alone rather than storing an empty reference.
PhVariant coercePropertyValue(PhObject *target, const std::string &name,
                              const PhVariant &value) {
  if (!target)
    return value;
  auto *type = target->typeInfo();
  void *object = target;
  PhPropertyInfo *property =
      type ? type->resolveProperty(name, object, &object) : nullptr;
  if (!property)
    return value;

  if (property->refType() && !property->meta(PhMeta::Owned)) {
    // A reference is written by id -- what a graph wire, a script or a text
    // field carries. Anything else is assumed to be the reference itself.
    if (!value.isString())
      return value;
    std::string error;
    PhVariant resolved = PhAssetServer::resolveReference(
        value.toString(), property->refType(), &error);
    if (!resolved.isValid())
      PH_LOG_WARN("cannot set {}.{}: {}", target->name(), name, error);
    return resolved;
  }

  if (!value.isString())
    return value;
  // Text is how a value arrives from a wire, a table or a message, so each
  // kind of property says what its text means: an enum's name, a number, a
  // colour's #rrggbb.
  if (auto *enumInfo = property->enumInfo()) {
    if (const auto number = enumInfo->fromString(value.toString()))
      return enumInfo->toVariant(*number);
    PH_LOG_WARN("cannot set {}.{}: no {} is called '{}'", target->name(), name,
                enumInfo->name(), value.toString());
    return PhVariant();
  }
  if (auto scalar = scalarFromText(*property, value.toString())) {
    if (!scalar->isValid())
      PH_LOG_WARN("cannot set {}.{}: '{}' is not a {}", target->name(), name,
                  value.toString(),
                  property->type()->typeInfo() == typeid(bool) ? "truth value"
                  : property->type()->typeInfo() == typeid(PhColor)
                      ? "colour (#rrggbb)"
                      : "number");
    return *scalar;
  }
  return value;
}
} // namespace

bool PhPropertyEditSession::applyDirect(PhObject *target,
                                        const std::string &name,
                                        const PhVariant &value) {
  auto *type = target ? target->typeInfo() : nullptr;
  void *owner = target;
  auto *property = type ? type->resolveProperty(name, owner, &owner) : nullptr;
  if (!property)
    return false;
  const PhVariant coerced = coercePropertyValue(target, name, value);
  return coerced.isValid() && property->setValue(owner, coerced);
}

PhVariant PhPropertyEditSession::read(PhObject *target,
                                      const std::string &name) {
  if (!target)
    return {};
  if (auto *t = target->typeInfo()) {
    void *o = target;
    if (auto *p = t->resolveProperty(name, o, &o))
      return p->getValue(o);
  }
  return {};
}

void PhPropertyEditSession::begin() {
  if (_depth++ == 0) {
    _captured.clear();
    _texts.clear();
  }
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
  auto captured = std::move(_captured);
  _captured.clear();
  _texts.clear();
  if (!cs)
    return;
  // No command for what ended on the same value it started with.
  std::erase_if(captured, [](const Captured &c) {
    return !c.target.get() ||
           PhReflectionArchive::valueEquals(c.oldValue, c.newValue);
  });
  const std::string label =
      captured.empty() ? std::string{} : "Set " + captured.front().property;
  PhCommandGroupScope group(cs, captured.size(), label);
  for (auto &c : captured)
    cs->execute(std::make_unique<PhSetPropertyCommand>(
        c.target.get(), c.property, c.oldValue, c.newValue, 0, c.afterApply));
}

PhPropertyEditSession::Captured &
PhPropertyEditSession::capture(PhObject *target, const std::string &name,
                               PhVariant oldValue, ApplyCallback afterApply) {
  const auto it = std::ranges::find_if(_captured, [&](const Captured &c) {
    return c.target.get() == target && c.property == name;
  });
  if (it != _captured.end())
    return *it;
  return _captured.emplace_back(PhRef<PhObject>(target), name,
                                std::move(oldValue), PhVariant(),
                                std::move(afterApply));
}

PhPropertyEditSession::Text *
PhPropertyEditSession::textOf(PhObject *target, const std::string &name) {
  if (_leavesLayers || !PhTextAnchor::isFor(*target, name))
    return nullptr;
  const auto it = std::ranges::find_if(
      _texts, [&](const Text &text) { return text.target.get() == target; });
  if (it != _texts.end())
    return &*it;
  return &_texts.emplace_back(PhRef<PhObject>(target),
                              PhTextAnchor::hold(*target, name));
}

void PhPropertyEditSession::apply(PhCommandServer *cs, PhObject *target,
                                  std::string name, PhVariant value,
                                  ApplyCallback afterApply) {
  if (!target)
    return;

  value = coercePropertyValue(target, name, value);
  if (!value.isValid())
    return;
  PhPartHolder::expectEdit(*target);

  if (_active) {
    Text *text = cs ? textOf(target, name) : nullptr;
    capture(target, name, read(target, name), afterApply).newValue = value;
    applyDirect(target, name, value); // live preview, no command yet
    if (auto moved = text && text->anchor ? text->anchor->keep() : std::nullopt)
      capture(moved->layer, moved->property, std::move(moved->before), {})
          .newValue = std::move(moved->now);
    phPropertyEdited(target);
    if (afterApply)
      afterApply(target);
    return;
  }

  // No active gesture: a single discrete edit. An unchanged value has nothing
  // to undo, so no command -- but the setter is still told, as it is during a
  // gesture. Writing a value can mean choosing it: a 2D node whose size
  // matches what its layer proposed must stop being refitted to its media.
  if (PhReflectionArchive::valueEquals(read(target, name), value)) {
    applyDirect(target, name, value);
    return;
  }
  if (cs && !_leavesLayers && PhTextAnchor::isFor(*target, name)) {
    // How large it then is, is seen once it is there.
    begin();
    apply(cs, target, std::move(name), std::move(value), std::move(afterApply));
    end(cs);
    return;
  }
  if (cs)
    cs->execute(std::make_unique<PhSetPropertyCommand>(
        target, std::move(name), std::move(value), 0, afterApply));
  else {
    applyDirect(target, name, value);
    phPropertyEdited(target);
    if (afterApply)
      afterApply(target);
  }
}
