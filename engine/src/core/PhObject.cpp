#include "core/PhObject.hpp"

#include "core/PhObjectChanges.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhObjectScript.hpp"
#include "math/PhRandom.hpp"
#include "reflection/PhReflection.hpp"

#include <atomic>
#include <format>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
// The object's own address, which is what its type's base casts start from:
// `this` is elsewhere when PhObject is not the first base.
void *mostDerived(const PhObject *object) {
  return const_cast<void *>(dynamic_cast<const void *>(object));
}
} // namespace

struct PhObject::Impl {
  static inline std::atomic<uint64_t> made{0};
  // Gone to for each change of thousands of objects, so close together.
  const uint64_t serial = made.fetch_add(1, std::memory_order_relaxed) + 1;
  std::atomic<uint64_t> revision{0};
  std::atomic<uint64_t> noted{0}; // PhObjectChanges::add
  PhSignal<PhPropertyChangeEvent> propertyChanged;
  std::string name;
  // What a PhRef watches this object by. Shared with every reference, so it
  // outlives the object and reads null after it.
  std::shared_ptr<PhObjectCell> self;
  // Those of the objects it was put in the place of (takeRefsOf), as long as
  // something refers to them.
  std::vector<std::shared_ptr<PhObjectCell>> before;
  // Null until something scripts this object, which is nearly always.
  std::unique_ptr<PhObjectScript> script;
  // Shared, not unique: that one would need the type to delete it.
  std::shared_ptr<PhAbsentValues> absent;
  std::shared_ptr<PhObjectExpressions> expressions;
  std::shared_ptr<PhPreviewValues> previewValues;
};

PhObject::PhObject() : PhObject(PhRandom::randId()) {}

PhObject::PhObject(std::string id) : _impl(std::make_unique<Impl>()) {
  _impl->self = std::make_shared<PhObjectCell>(std::move(id));
  _impl->self->where.store(this, std::memory_order_release);
  PhObjectRegistry::add(_impl->self);
}

PhObject::~PhObject() {
  PhObjectRegistry::remove(*_impl->self);
  invalidateRefs();
}

std::shared_ptr<const PhObjectCell> PhObject::_selfCell() const {
  return _impl->self;
}

void PhObject::setAffinity(const void *owner) {
  _impl->self->affinity.store(owner, std::memory_order_release);
  for (const auto &cell : _impl->before)
    cell->affinity.store(owner, std::memory_order_release);
}

const void *PhObject::affinity() const {
  return _impl->self->affinity.load(std::memory_order_acquire);
}

void PhObject::invalidateRefs() {
  _impl->self->where.store(nullptr, std::memory_order_release);
  for (const auto &cell : _impl->before)
    cell->where.store(nullptr, std::memory_order_release);
}

void PhObject::takeRefsOf(PhObject &before) {
  if (&before == this)
    return;
  auto cells = std::exchange(before._impl->before, {});
  PhObjectRegistry::remove(*before._impl->self);
  cells.push_back(std::exchange(before._impl->self,
                                std::make_shared<PhObjectCell>(before.id())));
  for (auto &cell : cells) {
    if (cell.use_count() == 1)
      continue; // nothing refers to it any more
    if (cell->id() != id())
      cell->setId(id());
    cell->affinity.store(affinity(), std::memory_order_release);
    cell->where.store(this, std::memory_order_release);
    _impl->before.push_back(std::move(cell));
  }
}

const std::string &PhObject::id() const { return _impl->self->id(); }

void PhObject::setId(std::string id) {
  if (_impl->self->id() == id)
    return;
  PhObjectRegistry::remove(*_impl->self);
  for (const auto &cell : _impl->before)
    cell->setId(id);
  _impl->self->setId(std::move(id));
  PhObjectRegistry::add(_impl->self);
  PhObjectRegistry::noteRename();
  notifyPropertyChanged("id");
}

PhAbsentValues *PhObject::absentValues() const { return _impl->absent.get(); }

void PhObject::setAbsentValues(std::shared_ptr<PhAbsentValues> values) {
  _impl->absent = std::move(values);
}

PhObjectExpressions *PhObject::expressions() const {
  return _impl->expressions.get();
}

void PhObject::setExpressions(
    std::shared_ptr<PhObjectExpressions> expressions) {
  _impl->expressions = std::move(expressions);
  notifyPropertyChanged("expressions");
}

PhPreviewValues *PhObject::previewValues() const {
  return _impl->previewValues.get();
}

void PhObject::setPreviewValues(std::shared_ptr<PhPreviewValues> values) {
  _impl->previewValues = std::move(values);
  noteChange();
}

PhObjectScript *PhObject::script() const { return _impl->script.get(); }

void PhObject::setScript(std::unique_ptr<PhObjectScript> script) {
  _impl->script = std::move(script);
  onScriptGiven();
  noteChange();
}

bool PhObject::reloadScript() {
  if (!_impl->script)
    return false;
  const bool bound = _impl->script->reload();
  // The type may have changed, so anything showing this object has to look
  // again.
  notifyPropertyChanged();
  return bound;
}

void PhObject::onScriptClassChanged() {}

PhTypeInfo *PhObject::typeInfo() const {
  // A scripted object *is* its script class: the exported members are its
  // properties, and everything reflection-driven -- serialization, the property
  // panel, the AI tools, the bindings -- follows from here without knowing that
  // scripts exist.
  if (_impl->script)
    if (PhTypeInfo *scripted = _impl->script->type())
      return scripted;
  return PhTypeRegistry::findType(&typeid(*this));
}

std::string PhObject::typeName() const {
  if (auto *type = typeInfo()) {
    return type->name();
  }
  return "Object";
}

bool PhObject::isInstanceOf(const std::string &typeName) const {
  auto *type = typeInfo();
  auto *targetType = PhTypeRegistry::findType(typeName);
  return type && targetType && type->isDerivedFrom(targetType);
}

PhVariant PhObject::getProperty(const std::string &name) const {
  void *adjustedObj = nullptr;
  auto *type = typeInfo();
  auto *property =
      type ? type->resolveProperty(name, mostDerived(this), &adjustedObj)
           : nullptr;
  if (!property)
    throw std::runtime_error(
        std::format("Type '{}' has no property '{}'", typeName(), name));

  PhPropertyResult result = property->tryGetValue(adjustedObj);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return result.value;
}

bool PhObject::setProperty(const std::string &name, const PhVariant &value) {
  void *adjustedObj = nullptr;
  auto *type = typeInfo();
  auto *property =
      type ? type->resolveProperty(name, mostDerived(this), &adjustedObj)
           : nullptr;
  if (!property)
    throw std::runtime_error(
        std::format("Type '{}' has no property '{}'", typeName(), name));

  PhPropertyResult result = property->trySetValue(adjustedObj, value);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return true;
}

PhVariant PhObject::invoke(const std::string &name,
                           const std::vector<PhVariant> &args) {
  void *adjustedObj = nullptr;
  auto *type = typeInfo();
  auto *method =
      type ? type->resolveMethod(name, args, mostDerived(this), &adjustedObj)
           : nullptr;
  if (!method)
    throw std::runtime_error(
        std::format("Type '{}' has no method '{}'", typeName(), name));

  PhInvokeResult result = method->tryCall(adjustedObj, args);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return result.value;
}

const std::string &PhObject::name() const { return _impl->name; }

void PhObject::setName(const std::string &name) {
  if (_impl->name == name) {
    return;
  }
  _impl->name = name;
  PhObjectRegistry::noteNaming();
  notifyPropertyChanged("name");
}

uint64_t PhObject::propertyRevision() const {
  return _impl->revision.load(std::memory_order_acquire);
}

uint64_t PhObject::serial() const { return _impl->serial; }

PhSignal<PhPropertyChangeEvent> &PhObject::propertyChanged() {
  return _impl->propertyChanged;
}

void PhObject::notifyPropertyChanged(std::string_view property,
                                     std::string_view above) {
  const uint64_t revision =
      _impl->revision.fetch_add(1, std::memory_order_acq_rel) + 1;
  noteChange();
  onPropertyChanged(property, above);
  // Thousands of nodes move each step, and hardly anyone listens.
  if (_impl->propertyChanged.empty())
    return;
  PhPropertyChangeEvent event;
  event.object = this;
  event.propertyPath.reserve(above.size() + property.size());
  event.propertyPath.append(above).append(property);
  event.revision = revision;
  _impl->propertyChanged.notify(event);
}

void PhObject::noteChange() const {
  PhObjectChanges::add(_impl->serial, _impl->noted);
}

// What PhObject's declaration says about its expressions, defined by the layer
// that knows them (PhObjectExpressions); see phDeclareScriptMembers.
void phDeclareExpressionMembers(PhType<PhObject> &type);

PH_REGISTRATION {
  PhType<PhPropertyChangeEvent>("PropertyChangeEvent")
      .module("Core")
      .property("propertyPath", &PhPropertyChangeEvent::propertyPath)
      .readOnlyProperty("revision", &PhPropertyChangeEvent::revision);

  PhType<PhObject> type("Object");
  type.module("Core")
      .constructor<>()
      .constructor<std::string>()
      .property("id", &PhObject::id, &PhObject::setId)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("typeName", &PhObject::typeName)
      .meta(PhMeta::EditorVisible, false)
      .property("name", &PhObject::name, &PhObject::setName);
  phDeclareScriptMembers(type);
  phDeclareExpressionMembers(type);
  type.method("reloadScript", &PhObject::reloadScript)
      .method("isInstanceOf", &PhObject::isInstanceOf)
      .params({"typeName"})
      .method("getProperty", &PhObject::getProperty)
      .params({"name"})
      .method("setProperty", &PhObject::setProperty)
      .params({"name", "value"})
      .method("invoke", &PhObject::invoke)
      .params({"name", "args"})
      .defaults({PhVariant(std::make_shared<std::vector<PhVariant>>())})
      .signal("propertyChanged", &PhObject::propertyChanged);
}
