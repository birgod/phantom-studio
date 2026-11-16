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
  if (!instance || !type || !root)
    return nullptr;
  if (type == root)
    return static_cast<PhObject *>(instance);
  if (!type->isDerivedFrom(root))
    return nullptr;
  return static_cast<PhObject *>(type->castTo(instance, root));
}

} // namespace

std::shared_ptr<PhScriptHandle> PhScriptHandle::of(const PhVariant &value) {
  if (!value.isObjectRef() && !value.isRawRef())
    return nullptr;
  const PhTypeInfo *type = PhTypeRegistry::getType(&value.getTypeInfo());
  if (std::shared_ptr<void> shared = value.getObjectRef()) {
    void *instance = shared.get();
    if (asObject(instance, type))
      shared.reset(); // the engine's, not the script's
    return std::make_shared<PhScriptHandle>(instance, type, std::move(shared));
  }
  if (void *raw = value.getRawPtr())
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

PhScriptHandle::PhScriptHandle(void *instance, const PhTypeInfo *type,
                               std::shared_ptr<void> owned)
    : _instance(instance), _type(type), _owned(std::move(owned)) {
  if (PhObject *object = asObject(instance, type)) {
    _watch = PhRef<PhObject>(object);
    _base = object;
    _watched = true;
    // Not the name: a handle is made on the script's thread, and the name is
    // the owner's to change. The id is fixed.
    _description = object->getTypeName() + " " + object->getId();
  } else {
    _description = type ? type->getName() : std::string("object");
  }
}

void *PhScriptHandle::get() const {
  if (!_watched)
    return _instance;
  const PhObject *now = _watch.get();
  if (!now)
    return nullptr;
  if (now == _base)
    return _instance;
  // Moved: the instance is where it was relative to the object.
  return const_cast<char *>(reinterpret_cast<const char *>(now)) +
         (static_cast<char *>(_instance) -
          reinterpret_cast<const char *>(_base));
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
