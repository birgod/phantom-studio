#include "scripting/PhScriptHandle.hpp"

#include "core/PhObject.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

namespace {

PhTypeInfo *objectType() {
  static PhTypeInfo *const type = PhTypeRegistry::getType<PhObject>();
  return type;
}

// The PhObject `instance` is, seen as `type`; null when it is no PhObject.
PhObject *asObject(void *instance, const PhTypeInfo *type) {
  PhTypeInfo *root = objectType();
  return type && root ? static_cast<PhObject *>(type->castTo(instance, root))
                      : nullptr;
}

} // namespace

std::shared_ptr<PhScriptHandle> PhScriptHandle::of(const PhVariant &value) {
  if (!value.isObjectRef() && !value.isRawRef())
    return nullptr;
  const PhTypeInfo *type = PhTypeRegistry::findType(&value.typeInfo());
  if (std::shared_ptr<void> shared = value.objectRef()) {
    void *instance = shared.get();
    if (asObject(instance, type))
      shared.reset(); // the engine's, not the script's
    return std::make_shared<PhScriptHandle>(instance, type, std::move(shared));
  }
  if (void *raw = value.rawPtr())
    return std::make_shared<PhScriptHandle>(raw, type);
  return nullptr;
}

std::shared_ptr<PhScriptHandle>
PhScriptHandle::owning(std::shared_ptr<void> instance, const PhTypeInfo *type) {
  if (!instance)
    return nullptr;
  void *raw = instance.get();
  return std::make_shared<PhScriptHandle>(raw, type, std::move(instance));
}

std::shared_ptr<PhScriptHandle> PhScriptHandle::watching(PhObject *object) {
  if (!object)
    return nullptr;
  return std::make_shared<PhScriptHandle>(object, objectType());
}

PhVariant PhScriptHandle::valueOf(PhObject *object) {
  if (!object)
    return {};
  if (PhTypeRegistry::findType(&typeid(*object)))
    return PhVariant::fromRawPtr(dynamic_cast<void *>(object),
                                 &typeid(*object));
  return PhVariant::fromRawPtr(object, &typeid(PhObject));
}

PhScriptHandle::PhScriptHandle(void *instance, const PhTypeInfo *type,
                               std::shared_ptr<void> owned)
    : _instance(instance), _type(type), _owned(std::move(owned)) {
  if (PhObject *object = asObject(instance, type)) {
    _watch = PhRef<PhObject>(object);
    _watched = true;
    // Not the name: a handle is made on the script's thread, and the name is
    // the owner's to change.
    _description = object->typeName() + " " + object->id();
  } else {
    _description = type ? type->name() : std::string("object");
  }
}

void *PhScriptHandle::get() const {
  return !_watched || _watch.isValid() ? _instance : nullptr;
}

void *PhScriptHandle::resolve() const {
  if (void *instance = get())
    return instance;
  throw PhObjectGoneError(_description + " was destroyed");
}

PhObject *PhScriptHandle::object() const {
  return _watched ? _watch.get() : nullptr;
}

std::shared_ptr<void> PhScriptHandle::shared() const {
  if (!_owned)
    return nullptr;
  return std::shared_ptr<void>(_owned, get());
}
