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
std::atomic<int64_t> nextRuntimeId{1};

bool typeHasMethod(const PhTypeInfo *type, const std::string &name) {
  if (!type)
    return false;
  if (type->hasMethod(name))
    return true;
  for (size_t i = 0; i < type->getBaseClassCount(); ++i) {
    if (auto *base = type->getBaseClassAt(i)) {
      if (typeHasMethod(base->getType(), name))
        return true;
    }
  }
  return false;
}

PhMethodInfo *findMethod(PhTypeInfo *type, const std::string &name, void *obj,
                         void **adjustedObj) {
  if (!type)
    return nullptr;
  if (auto *method = type->getMethod(name)) {
    if (adjustedObj)
      *adjustedObj = obj;
    return method;
  }
  for (size_t i = 0; i < type->getBaseClassCount(); ++i) {
    auto *base = type->getBaseClassAt(i);
    if (!base || !base->getType())
      continue;
    void *basePtr = obj ? base->cast(obj) : nullptr;
    if (auto *method = findMethod(base->getType(), name, basePtr, adjustedObj))
      return method;
  }
  return nullptr;
}

// Reflected name of a declared type. The Info classes resolve the PhTypeInfo
// themselves, so this only has to handle a type nobody registered.
std::string reflectedTypeName(PhTypeInfo *type, const std::type_info *typeId) {
  if (type)
    return type->getName();
  return typeId ? typeId->name() : "void";
}
} // namespace

struct PhObject::Impl {
  std::string id;
  int64_t runtimeId = 0;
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
  _impl->id = std::move(id);
  _impl->runtimeId = nextRuntimeId.fetch_add(1, std::memory_order_relaxed);
  _impl->self = std::make_shared<PhObjectCell>();
  _impl->self->where.store(this, std::memory_order_release);
  PhObjectRegistry::registerObject(_impl->id, this);
}

PhObject::~PhObject() {
  if (_impl) {
    PhObjectRegistry::unregisterObject(_impl->id, this);
    _impl->self->where.store(nullptr, std::memory_order_release);
  }
}

PhObject::PhObject(PhObject &&other) noexcept : _impl(std::move(other._impl)) {
  if (_impl) {
    _impl->self->where.store(this, std::memory_order_release);
    PhObjectRegistry::registerObject(_impl->id, this); // re-point id -> this
  }
}

PhObject &PhObject::operator=(PhObject &&other) noexcept {
  if (this != &other) {
    if (_impl) {
      PhObjectRegistry::unregisterObject(_impl->id, this);
      _impl->self->where.store(nullptr, std::memory_order_release);
    }
    _impl = std::move(other._impl);
    if (_impl) {
      _impl->self->where.store(this, std::memory_order_release);
      PhObjectRegistry::registerObject(_impl->id, this);
    }
  }
  return *this;
}

std::shared_ptr<const PhObjectCell> PhObject::_selfCell() const {
  // A moved-from object has no Impl and nothing to point at.
  return _impl ? _impl->self : nullptr;
}

void PhObject::setAffinity(const void *owner) {
  if (_impl)
    _impl->self->affinity.store(owner, std::memory_order_release);
}

const void *PhObject::getAffinity() const {
  return _impl ? _impl->self->affinity.load(std::memory_order_acquire)
               : nullptr;
}

void PhObject::invalidateRefs() {
  if (_impl)
    _impl->self->where.store(nullptr, std::memory_order_release);
}

const std::string &PhObject::getId() const { return _impl->id; }

void PhObject::setId(std::string id) {
  if (_impl->id == id) {
    return;
  }
  PhObjectRegistry::unregisterObject(_impl->id, this);
  _impl->id = std::move(id);
  PhObjectRegistry::registerObject(_impl->id, this);
  notifyPropertyChanged("id");
}

int64_t PhObject::getRuntimeId() const { return _impl->runtimeId; }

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

PhTypeInfo *PhObject::getTypeInfo() const {
  // A scripted object *is* its script class: the exported members are its
  // properties, and everything reflection-driven -- serialization, the property
  // panel, the AI tools, the bindings -- follows from here without knowing that
  // scripts exist.
  if (_impl->script)
    if (PhTypeInfo *scripted = _impl->script->scriptType())
      return scripted;
  return PhTypeRegistry::getType(&typeid(*this));
}

std::string PhObject::getTypeName() const {
  if (auto *type = getTypeInfo()) {
    return type->getName();
  }
  return "Object";
}

bool PhObject::isA(const std::string &typeName) const {
  auto *type = getTypeInfo();
  auto *targetType = PhTypeRegistry::getTypeByName(typeName);
  return type && targetType && type->isDerivedFrom(targetType);
}

std::vector<std::string> PhObject::getPropertyNames() const {
  const PhTypeInfo *type = getTypeInfo();
  return type ? type->getAllPropertyNames() : std::vector<std::string>{};
}

std::vector<std::string> PhObject::getMethodNames() const {
  const PhTypeInfo *type = getTypeInfo();
  return type ? type->getAllMethodNames() : std::vector<std::string>{};
}

bool PhObject::hasProperty(const std::string &name) const {
  void *adjustedObj = nullptr;
  if (auto *type = getTypeInfo())
    return type->findProperty(name, const_cast<PhObject *>(this), &adjustedObj);
  return false;
}

bool PhObject::hasMethod(const std::string &name) const {
  return typeHasMethod(getTypeInfo(), name);
}

std::string PhObject::getPropertyTypeName(const std::string &name) const {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *property = type ? type->findProperty(name, const_cast<PhObject *>(this),
                                             &adjustedObj)
                        : nullptr;
  if (!property)
    throw std::runtime_error(
        std::format("Type '{}' has no property '{}'", getTypeName(), name));
  return property->getType() ? property->getType()->getName() : "<unknown>";
}

std::string PhObject::getMethodReturnTypeName(const std::string &name) const {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *method =
      findMethod(type, name, const_cast<PhObject *>(this), &adjustedObj);
  if (!method)
    throw std::runtime_error(
        std::format("Type '{}' has no method '{}'", getTypeName(), name));
  return reflectedTypeName(method->getReturnType(), method->getReturnTypeId());
}

std::vector<std::string>
PhObject::getMethodParameterNames(const std::string &name) const {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *method =
      findMethod(type, name, const_cast<PhObject *>(this), &adjustedObj);
  if (!method)
    throw std::runtime_error(
        std::format("Type '{}' has no method '{}'", getTypeName(), name));

  std::vector<std::string> names;
  names.reserve(method->getParameterCount());
  for (const auto &parameter : method->getParameters())
    names.push_back(parameter.getName());
  return names;
}

std::vector<std::string>
PhObject::getMethodParameterTypeNames(const std::string &name) const {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *method =
      findMethod(type, name, const_cast<PhObject *>(this), &adjustedObj);
  if (!method)
    throw std::runtime_error(
        std::format("Type '{}' has no method '{}'", getTypeName(), name));

  // Parameters carry both representations, so this reads them directly instead
  // of re-resolving the typeid list.
  std::vector<std::string> typeNames;
  const auto &parameters = method->getParameters();
  typeNames.reserve(parameters.size());
  for (const auto &parameter : parameters)
    typeNames.push_back(
        reflectedTypeName(parameter.getType(), parameter.getTypeId()));
  return typeNames;
}

PhVariant PhObject::getProperty(const std::string &name) const {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *property = type ? type->findProperty(name, const_cast<PhObject *>(this),
                                             &adjustedObj)
                        : nullptr;
  if (!property)
    throw std::runtime_error(
        std::format("Type '{}' has no property '{}'", getTypeName(), name));

  PhPropertyResult result = property->tryGetValue(adjustedObj);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return result.value;
}

bool PhObject::setProperty(const std::string &name, const PhVariant &value) {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *property =
      type ? type->findProperty(name, this, &adjustedObj) : nullptr;
  if (!property)
    throw std::runtime_error(
        std::format("Type '{}' has no property '{}'", getTypeName(), name));

  PhPropertyResult result = property->trySetValue(adjustedObj, value);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return true;
}

PhVariant PhObject::invoke(const std::string &name,
                           const std::vector<PhVariant> &args) {
  void *adjustedObj = nullptr;
  auto *type = getTypeInfo();
  auto *method = findMethod(type, name, this, &adjustedObj);
  if (!method)
    throw std::runtime_error(
        std::format("Type '{}' has no method '{}'", getTypeName(), name));

  PhInvokeResult result = method->tryCall(adjustedObj, args);
  if (!result.success)
    throw std::runtime_error(result.diagnostic);
  return result.value;
}

const std::string &PhObject::getName() const { return _impl->name; }

void PhObject::setName(const std::string &name) {
  if (_impl->name == name) {
    return;
  }
  _impl->name = name;
  notifyPropertyChanged("name");
}

uint64_t PhObject::getPropertyRevision() const {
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
      .property("id", &PhObject::getId, &PhObject::setId)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("runtimeId", &PhObject::getRuntimeId)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("typeName", &PhObject::getTypeName)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("propertyNames", &PhObject::getPropertyNames)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("methodNames", &PhObject::getMethodNames)
      .meta(PhMeta::EditorVisible, false)
      .property("name", &PhObject::getName, &PhObject::setName)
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
      .method("hasProperty", &PhObject::hasProperty)
      .params({"name"})
      .method("hasMethod", &PhObject::hasMethod)
      .params({"name"})
      .method("getPropertyTypeName", &PhObject::getPropertyTypeName)
      .params({"name"})
      .method("getMethodReturnTypeName", &PhObject::getMethodReturnTypeName)
      .params({"name"})
      .method("getMethodParameterNames", &PhObject::getMethodParameterNames)
      .params({"name"})
      .method("getMethodParameterTypeNames",
              &PhObject::getMethodParameterTypeNames)
      .params({"name"})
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
