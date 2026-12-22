#include "core/PhObject.hpp"

#include "core/PhObjectRegistry.hpp"
#include "core/PhObjectScript.hpp"
#include "math/PhRandom.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchive.hpp"

#include <atomic>
#include <format>
#include <map>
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
  std::string name;
  std::atomic<uint64_t> revision{0};
  PhSignal<PhPropertyChangeEvent> propertyChanged;
  // What a PhRef watches this object by. Shared with every reference, so it
  // outlives the object and reads null after it.
  std::shared_ptr<PhObjectCell> self;
  // Null until something scripts this object, which is nearly always.
  std::unique_ptr<PhObjectScript> script;
  // Null unless a file gave a property something no loaded type makes.
  std::unique_ptr<std::map<std::string, PhArchive>> absent;
};

PhObject::PhObject() : PhObject(PhRandom::randId()) {}

PhObject::PhObject(std::string id) : _impl(std::make_unique<Impl>()) {
  _impl->self = std::make_shared<PhObjectCell>(std::move(id));
  _impl->self->where.store(this, std::memory_order_release);
  PhObjectRegistry::add(_impl->self);
}

PhObject::~PhObject() {
  PhObjectRegistry::remove(*_impl->self);
  _impl->self->where.store(nullptr, std::memory_order_release);
}

std::shared_ptr<const PhObjectCell> PhObject::_selfCell() const {
  return _impl->self;
}

void PhObject::setAffinity(const void *owner) {
  _impl->self->affinity.store(owner, std::memory_order_release);
}

const void *PhObject::affinity() const {
  return _impl->self->affinity.load(std::memory_order_acquire);
}

void PhObject::invalidateRefs() {
  _impl->self->where.store(nullptr, std::memory_order_release);
}

const std::string &PhObject::id() const { return _impl->self->id(); }

void PhObject::setId(std::string id) {
  if (_impl->self->id() == id)
    return;
  PhObjectRegistry::remove(*_impl->self);
  _impl->self->setId(std::move(id));
  PhObjectRegistry::add(_impl->self);
  notifyPropertyChanged("id");
}

const PhArchive *PhObject::absentValue(const std::string &property) const {
  if (!_impl->absent)
    return nullptr;
  const auto it = _impl->absent->find(property);
  return it != _impl->absent->end() ? &it->second : nullptr;
}

void PhObject::setAbsentValue(const std::string &property,
                              const PhArchive &value) {
  if (!_impl->absent)
    _impl->absent = std::make_unique<std::map<std::string, PhArchive>>();
  (*_impl->absent)[property] = value;
}

bool PhObject::hasAbsentValues() const {
  return _impl->absent && !_impl->absent->empty();
}

PhObjectScript *PhObject::script() const { return _impl->script.get(); }

void PhObject::setScript(std::unique_ptr<PhObjectScript> script) {
  _impl->script = std::move(script);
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
  notifyPropertyChanged("name");
}

uint64_t PhObject::propertyRevision() const {
  return _impl->revision.load(std::memory_order_acquire);
}

PhSignal<PhPropertyChangeEvent> &PhObject::propertyChanged() {
  return _impl->propertyChanged;
}

void PhObject::notifyPropertyChanged(std::string_view property) {
  PhPropertyChangeEvent event;
  event.object = this;
  event.propertyPath = std::string(property);
  event.revision = _impl->revision.fetch_add(1, std::memory_order_acq_rel) + 1;
  _impl->propertyChanged.notify(event);
}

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
