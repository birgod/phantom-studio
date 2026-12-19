#include "core/PhObject.hpp"

#include "core/PhObjectRegistry.hpp"
#include "math/PhRandom.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptHost.hpp"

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
  std::string name;
  std::atomic<uint64_t> revision{0};
  PhSignal<PhPropertyChangeEvent> propertyChanged;
  // What a PhRef watches this object by. Shared with every reference, so it
  // outlives the object and reads null after it.
  std::shared_ptr<PhObjectCell> self;
  // Null until something scripts this object, which is nearly always.
  std::unique_ptr<PhScriptHost> script;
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

// The C++ type is the answer for every ordinary object. Instances whose type is
// defined outside C++ (a script class) override this to name that type instead.
PhScriptHost *PhObject::scriptHost() const { return _impl->script.get(); }

PhScriptHost &PhObject::ensureScriptHost() {
  if (!_impl->script)
    _impl->script = std::make_unique<PhScriptHost>(*this);
  return *_impl->script;
}

bool PhObject::hasScript() const {
  return _impl->script && _impl->script->scriptType() != nullptr;
}

bool PhObject::reloadScript() {
  PhScriptHost *host = _impl->script.get();
  if (!host)
    return false;
  const bool attached = host->scriptInstance() ? host->attachScript()
                                               : host->resolveScriptClass();
  // The type may have changed, so anything showing this object has to look
  // again.
  notifyPropertyChanged();
  return attached;
}

void PhObject::onScriptClassChanged() {}

PhTypeInfo *PhObject::typeInfo() const {
  // A scripted object *is* its script class: the exported members are its
  // properties, and everything reflection-driven -- serialization, the property
  // panel, the AI tools, the bindings -- follows from here without knowing that
  // scripts exist.
  if (_impl->script)
    if (PhTypeInfo *scripted = _impl->script->scriptType())
      return scripted;
  return PhTypeRegistry::findType(&typeid(*this));
}

std::string PhObject::typeName() const {
  if (auto *type = typeInfo()) {
    return type->name();
  }
  return "Object";
}

bool PhObject::isA(const std::string &typeName) const {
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

PhObject::PropertyChangeConnectionId
PhObject::onPropertyChanged(PropertyChangeCallback callback) {
  return _impl->propertyChanged.connect(std::move(callback));
}

void PhObject::disconnectPropertyChanged(PropertyChangeConnectionId id) {
  _impl->propertyChanged.disconnect(id);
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
      .property(
          "propertyPath",
          [](const PhPropertyChangeEvent &e) { return e.propertyPath; },
          [](PhPropertyChangeEvent &e, const std::string &v) {
            e.propertyPath = v;
          })
      .readonly_property("revision",
                         [](const PhPropertyChangeEvent &e) -> uint64_t {
                           return e.revision;
                         });

  PhType<PhObject>("Object")
      .module("Core")
      .constructor<>()
      .constructor<std::string>()
      .property("id", &PhObject::id, &PhObject::setId)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("typeName", &PhObject::typeName)
      .meta(PhMeta::EditorVisible, false)
      .property("name", &PhObject::name, &PhObject::setName)
      // Where this object's script comes from, if it has one. On PhObject
      // because any object can run a script -- the alternative was a class per
      // kind of scriptable thing, each republishing the same five fields.
      //
      // Not a row in the panel: it shows a Script section when there is one,
      // which is a different shape from a value object's rows.
      .property(
          "script",
          [](const PhObject &o) {
            PhScriptHost *host = o.scriptHost();
            return host ? host->scriptSource() : PhScriptSource{};
          },
          [](PhObject &o, const PhScriptSource &source) {
            o.ensureScriptHost().setScriptSource(source);
          })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::OmitWhen, "empty")
      .readonly_property("scriptDiagnostic",
                         [](const PhObject &o) {
                           PhScriptHost *host = o.scriptHost();
                           return host ? host->scriptDiagnostic()
                                       : std::string();
                         })
      .meta(PhMeta::EditorVisible, false)
      .method("reloadScript", &PhObject::reloadScript)
      .method("isA", &PhObject::isA)
      .params({"typeName"})
      .method("getProperty", &PhObject::getProperty)
      .params({"name"})
      .method("setProperty", &PhObject::setProperty)
      .params({"name", "value"})
      .method("invoke", &PhObject::invoke)
      .params({"name", "args"})
      .defaults({PhVariant(std::make_shared<std::vector<PhVariant>>())})
      .signal<PhPropertyChangeEvent>("propertyChanged",
                                     &PhObject::onPropertyChanged,
                                     &PhObject::disconnectPropertyChanged);
}
